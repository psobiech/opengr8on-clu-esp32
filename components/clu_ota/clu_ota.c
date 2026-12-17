/**
 * @file clu_ota.c
 * @brief Password-protected firmware update over HTTP (POST /ota), settings update (POST /cfg),
 * log stream (GET /log) and rollback confirmation.
 */
#include "clu_ota.h"
#include "clu_telnet.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_app_desc.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "ota_page.h"

static const char *TAG = "clu_ota";

#define OTA_PASS_MIN 8
#define OTA_PASS_MAX 64
#define OTA_BUF 4096
#define OTA_FAIL_DELAY_MS 2000   // per wrong password: one request at a time -> ~0.5 guesses / s
#define OTA_REBOOT_DELAY_MS 500  // lets the response leave before the restart
#define OTA_RECV_RETRIES 3       // consecutive receive timeouts tolerated
#define OTA_LOG_STEP (256 * 1024)
#define OTA_CONFIRM_UPTIME_US (60 * 1000000LL) // a new image must run this long (network up) to be kept
#define CFG_PART "cfg" // provisioning partition and its namespace (tools/mknvs.py, clu_state.c)
#define CFG_PASS_KEY "ota_pass"
#define LOG_CHUNK 512
#define LOG_POLL_MS 100
#define LOG_KEEPALIVE_MS 2000 // idle stream: one NUL byte this often, so both ends notice a dead connection
#define LOG_TASK_STACK 4096

/** @brief One GET /log response, streamed by log_stream_task. */
typedef struct {
    httpd_req_t *request;   // async copy (httpd_req_async_handler_begin)
    uint64_t read_position; // clu_telnet_read() position
    uint32_t viewer;        // s_log_viewer when it started
} log_stream_t;

static char s_pass[OTA_PASS_MAX + 1];
static esp_timer_handle_t s_confirm_timer; // clu_ota_confirm() armed: marks the image valid when it fires
static char s_origin[128]; // CORS: the one origin allowed to call POST /ota from a browser, "" = none
static volatile uint32_t s_log_viewer; // newest GET /log stream: an older one ends

static bool pending_verify(void);
static void confirm_timer_expired(void *arg);
static void confirm_on_restart(void);
static void mark_valid(const char *why);
static esp_err_t cfg_post(httpd_req_t *req);
static esp_err_t cfg_sink(void *context, const void *data, size_t data_length);
static bool cfg_image_valid(void);
static esp_err_t cfg_flash(const esp_partition_t *cfg_part, const void *image);
static esp_err_t log_get(httpd_req_t *req);
static void log_stream_task(void *context);

/** @brief Value of one base64 character, -1 when not in the alphabet. */
static int b64_val(char character)
{
    if (character >= 'A' && character <= 'Z') return character - 'A';
    if (character >= 'a' && character <= 'z') return character - 'a' + 26;
    if (character >= '0' && character <= '9') return character - '0' + 52;
    if (character == '+') return 62;
    if (character == '/') return 63;
    return -1;
}

/**
 * @brief Decode base64 (padding optional, nothing after it).
 * @return Decoded length, -1 when malformed or longer than @p cap.
 */
static int b64_decode(const char *in, char *out, size_t cap)
{
    size_t decoded_length = 0;
    uint32_t acc = 0;
    int bits = 0, pad = 0;
    for (; *in; in++) {
        if (*in == '=') {
            pad++;
            continue;
        }
        int digit_value = b64_val(*in);
        if (digit_value < 0 || pad) {
            return -1;
        }
        acc = acc << 6 | (uint32_t)digit_value;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (decoded_length >= cap) {
                return -1;
            }
            out[decoded_length++] = (char)(acc >> bits);
        }
    }
    return pad > 2 ? -1 : (int)decoded_length;
}

/** @brief Compare with the configured password; time depends only on its length. */
static bool pass_ok(const char *got, size_t len)
{
    size_t want = strlen(s_pass);
    unsigned diff = len != want;
    for (size_t i = 0; i < want; i++) {
        diff |= (uint8_t)s_pass[i] ^ (uint8_t)(i < len ? got[i] : 0);
    }
    return diff == 0;
}

/** @brief "Authorization: Basic base64(user:password)" with the right password (user ignored). */
static bool authorized(httpd_req_t *req)
{
    char hdr[192];
    if (httpd_req_get_hdr_value_str(req, "Authorization", hdr, sizeof hdr) != ESP_OK ||
        strncasecmp(hdr, "Basic ", 6) != 0) {
        return false;
    }
    char cred[136];
    int credential_length = b64_decode(hdr + 6, cred, sizeof cred);
    const char *colon = credential_length > 0 ? memchr(cred, ':', (size_t)credential_length) : NULL;
    if (!colon) {
        return false;
    }
    colon++;
    return pass_ok(colon, (size_t)(cred + credential_length - colon));
}

/** @brief CORS: let the configured origin read the response. */
static void cors(httpd_req_t *req)
{
    if (s_origin[0]) {
        httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", s_origin);
        httpd_resp_set_hdr(req, "Vary", "Origin");
    }
}

/** @brief Send a short plain-text response with the given status line. */
static esp_err_t reply(httpd_req_t *req, const char *status, const char *msg)
{
    cors(req);
    httpd_resp_set_status(req, status);
    httpd_resp_sendstr(req, msg);
    return ESP_FAIL; // errors close the connection (any unread body is dropped with it)
}

/** @brief Consumer of the received body, called in order with consecutive pieces. */
typedef esp_err_t (*body_sink_t)(void *context, const void *data, size_t data_length);

/** @brief Receive the whole body, handing it piece by piece to @p sink. */
static esp_err_t receive(httpd_req_t *req, body_sink_t sink, void *sink_context)
{
    char *buf = malloc(OTA_BUF);
    if (!buf) {
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = ESP_OK;
    size_t left = req->content_len, next_log = OTA_LOG_STEP;
    int timeouts = 0;
    while (left > 0 && err == ESP_OK) {
        int received_count = httpd_req_recv(req, buf, left < OTA_BUF ? left : OTA_BUF);
        if (received_count == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < OTA_RECV_RETRIES) {
            continue;
        }
        if (received_count <= 0) {
            ESP_LOGE(TAG, "upload interrupted, %u bytes missing", (unsigned)left);
            err = ESP_ERR_TIMEOUT;
            break;
        }
        timeouts = 0;
        err = sink(sink_context, buf, (size_t)received_count);
        left -= (size_t)received_count;
        if (req->content_len - left >= next_log) {
            ESP_LOGI(TAG, "%u / %u bytes", (unsigned)(req->content_len - left), (unsigned)req->content_len);
            next_log += OTA_LOG_STEP;
        }
    }
    free(buf);
    return err;
}

/** @brief receive() sink: write to the OTA handle. */
static esp_err_t ota_sink(void *context, const void *data, size_t data_length)
{
    return esp_ota_write(*(esp_ota_handle_t *)context, data, data_length);
}

/** @brief POST /ota: authenticate, write the image to the next slot, verify, boot it. */
static esp_err_t ota_post(httpd_req_t *req)
{
    if (!authorized(req)) {
        ESP_LOGW(TAG, "update refused: wrong or missing password");
        vTaskDelay(pdMS_TO_TICKS(OTA_FAIL_DELAY_MS));
        // no WWW-Authenticate: browsers would pop up their own login dialog over the page's
        return reply(req, "401 Unauthorized", "wrong or missing password\n");
    }
    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    if (!part) {
        return reply(req, "500 Internal Server Error", "no OTA partition\n");
    }
    if (req->content_len == 0) {
        return reply(req, "411 Length Required", "send the image as the request body (Content-Length)\n");
    }
    if (req->content_len > part->size) {
        return reply(req, "413 Content Too Large", "image larger than the OTA partition\n");
    }
    ESP_LOGW(TAG, "update: %u bytes -> %s", (unsigned)req->content_len, part->label);

    esp_ota_handle_t ota_handle;
    esp_err_t err = esp_ota_begin(part, OTA_WITH_SEQUENTIAL_WRITES, &ota_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_begin: %s", esp_err_to_name(err));
        return reply(req, "500 Internal Server Error", "cannot start the update\n");
    }
    err = receive(req, ota_sink, &ota_handle);
    if (err != ESP_OK) {
        esp_ota_abort(ota_handle);
        ESP_LOGE(TAG, "update failed: %s", esp_err_to_name(err));
        return reply(req, "500 Internal Server Error", "upload / flash write failed\n");
    }
    err = esp_ota_end(ota_handle); // verifies header, chip and SHA-256
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "image rejected: %s", esp_err_to_name(err));
        return reply(req, "400 Bad Request", "not a valid application image for this chip "
                                             "(use the -ota.bin image, not the full one)\n");
    }
    esp_app_desc_t desc = {0};
    const esp_app_desc_t *run = esp_app_get_description();
    if (esp_ota_get_partition_description(part, &desc) != ESP_OK ||
        strncmp(desc.project_name, run->project_name, sizeof desc.project_name) != 0) {
        ESP_LOGE(TAG, "image rejected: project \"%.32s\", not \"%.32s\"", desc.project_name, run->project_name);
        return reply(req, "400 Bad Request", "not OpenGr8on CLU firmware\n");
    }
    err = esp_ota_set_boot_partition(part);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_set_boot_partition: %s", esp_err_to_name(err));
        return reply(req, "500 Internal Server Error", "cannot select the new image\n");
    }
    ESP_LOGW(TAG, "firmware %.32s written to %s, restarting", desc.version, part->label);
    cors(req);
    httpd_resp_sendstr(req, "OK, restarting\n");
    vTaskDelay(pdMS_TO_TICKS(OTA_REBOOT_DELAY_MS));
    esp_restart();
    return ESP_OK;
}

/**
 * @brief OPTIONS /ota, /cfg and /log: CORS preflight (Authorization and Content-Type are not "simple"). Also
 * answers Chrome's local / private network access check for pages served over HTTPS.
 */
static esp_err_t ota_options(httpd_req_t *req)
{
    cors(req);
    if (s_origin[0]) {
        httpd_resp_set_hdr(req, "Access-Control-Allow-Methods", "GET, POST");
        httpd_resp_set_hdr(req, "Access-Control-Allow-Headers", "Authorization, Content-Type");
        httpd_resp_set_hdr(req, "Access-Control-Allow-Private-Network", "true");
        httpd_resp_set_hdr(req, "Access-Control-Max-Age", "600");
    }
    httpd_resp_set_status(req, "204 No Content");
    return httpd_resp_send(req, NULL, 0);
}

/** @brief GET /: the upload page (ota_page.h) with the running firmware version. */
static esp_err_t ota_page(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_send_chunk(req, OTA_PAGE_HEAD, HTTPD_RESP_USE_STRLEN);
    const esp_app_desc_t *app_description = esp_app_get_description();
    char ver[sizeof app_description->version + 1];
    size_t version_length = 0;
    for (size_t i = 0; i < sizeof app_description->version && app_description->version[i]; i++) {
        char version_character = app_description->version[i];
        ver[version_length++] = version_character == '<' || version_character == '>' || version_character == '&' || version_character == '"' ? '?' : version_character; // git describe never has these
    }
    ver[version_length] = 0;
    httpd_resp_send_chunk(req, ver, HTTPD_RESP_USE_STRLEN);
    httpd_resp_send_chunk(req, OTA_PAGE_TAIL, HTTPD_RESP_USE_STRLEN);
    return httpd_resp_send_chunk(req, NULL, 0);
}

bool clu_ota_start(const clu_ota_cfg_t *cfg)
{
    const char *ota_password = cfg->password ? cfg->password : "";
    size_t password_length = strlen(ota_password);
    if (!password_length) {
        ESP_LOGI(TAG, "no OTA password: network updates off");
        return false;
    }
    if (password_length < OTA_PASS_MIN || password_length > OTA_PASS_MAX) {
        ESP_LOGE(TAG, "OTA password must be %d..%d characters: network updates off", OTA_PASS_MIN, OTA_PASS_MAX);
        return false;
    }
    memcpy(s_pass, ota_password, password_length + 1);
    const char *configured_origin = cfg->cors_origin ? cfg->cors_origin : "";
    if (strlen(configured_origin) >= sizeof s_origin) {
        ESP_LOGE(TAG, "CORS origin too long, ignored");
        configured_origin = "";
    }
    strcpy(s_origin, configured_origin);

    httpd_config_t server_config = HTTPD_DEFAULT_CONFIG();
    server_config.server_port = cfg->port;
    server_config.max_open_sockets = 3; // a GET /log stream holds one (never purged) while updates use the others
    server_config.max_uri_handlers = 7;
    server_config.lru_purge_enable = true;
    server_config.recv_wait_timeout = 10;
    server_config.stack_size = 6144;
    httpd_handle_t srv;
    esp_err_t err = httpd_start(&srv, &server_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "HTTP server on port %u: %s", (unsigned)cfg->port, esp_err_to_name(err));
        return false;
    }
    static const httpd_uri_t uris[] = {
        {.uri = "/ota", .method = HTTP_POST, .handler = ota_post},
        {.uri = "/ota", .method = HTTP_OPTIONS, .handler = ota_options},
        {.uri = "/", .method = HTTP_GET, .handler = ota_page},
        {.uri = "/cfg", .method = HTTP_POST, .handler = cfg_post},
        {.uri = "/cfg", .method = HTTP_OPTIONS, .handler = ota_options},
        {.uri = "/log", .method = HTTP_GET, .handler = log_get},
        {.uri = "/log", .method = HTTP_OPTIONS, .handler = ota_options},
    };
    for (size_t i = 0; i < sizeof uris / sizeof uris[0]; i++) {
        httpd_register_uri_handler(srv, &uris[i]);
    }
    ESP_LOGI(TAG, "network updates on: http://<CLU IP>:%u/ (page), POST /ota, POST /cfg, GET /log", (unsigned)cfg->port);
    return true;
}

void clu_ota_confirm(void)
{
    if (s_confirm_timer || !pending_verify()) {
        return; // already armed (every IP event calls this), or nothing to confirm
    }
    // A restart on purpose (OM reset after a script upload, MQTT restart, the next update) keeps
    // the image; only a panic or watchdog reset before the timer rolls it back.
    if (esp_register_shutdown_handler(confirm_on_restart) != ESP_OK) {
        ESP_LOGW(TAG, "no shutdown handler slot: a restart before the confirmation rolls back");
    }
    int64_t remaining_us = OTA_CONFIRM_UPTIME_US - esp_timer_get_time();
    const esp_timer_create_args_t timer_args = {.callback = confirm_timer_expired, .name = "ota_confirm"};
    if (remaining_us <= 0 || esp_timer_create(&timer_args, &s_confirm_timer) != ESP_OK ||
        esp_timer_start_once(s_confirm_timer, (uint64_t)remaining_us) != ESP_OK) {
        mark_valid("network up");
        return;
    }
    ESP_LOGW(TAG, "new firmware: confirmed in %d s unless it crashes before (rollback)",
             (int)(remaining_us / 1000000));
}

/** @brief True if the running image is a fresh OTA image still pending verification. */
static bool pending_verify(void)
{
    esp_ota_img_states_t image_state;
    return esp_ota_get_state_partition(esp_ota_get_running_partition(), &image_state) == ESP_OK &&
           image_state == ESP_OTA_IMG_PENDING_VERIFY;
}

/** @brief esp_timer callback: the new image ran OTA_CONFIRM_UPTIME_US with the network up. */
static void confirm_timer_expired(void *arg)
{
    (void)arg;
    mark_valid("ran 60 s with the network up");
}

/** @brief Shutdown handler (esp_restart, not a panic): the image restarts on purpose. */
static void confirm_on_restart(void)
{
    mark_valid("restart on purpose");
}

/** @brief Mark the running image valid (no rollback) if it is still pending verification. */
static void mark_valid(const char *why)
{
    if (pending_verify() && esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
        ESP_LOGW(TAG, "new firmware confirmed (%s): no rollback", why);
    }
}

/** @brief POST /cfg: authenticate, replace the "cfg" partition with the uploaded image, restart. */
static esp_err_t cfg_post(httpd_req_t *req)
{
    if (!authorized(req)) {
        ESP_LOGW(TAG, "settings update refused: wrong or missing password");
        vTaskDelay(pdMS_TO_TICKS(OTA_FAIL_DELAY_MS));
        return reply(req, "401 Unauthorized", "wrong or missing password\n");
    }
    const esp_partition_t *cfg_part =
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, CFG_PART);
    if (!cfg_part) {
        return reply(req, "404 Not Found", "no cfg partition\n");
    }
    if (req->content_len != cfg_part->size) {
        char message[96];
        snprintf(message, sizeof message, "send the cfg image (tools/mknvs.py) as the body, exactly %u bytes\n",
                 (unsigned)cfg_part->size);
        return reply(req, "400 Bad Request", message);
    }
    // the new image, and the old one to put back when the new one is not usable
    uint8_t *new_image = malloc(cfg_part->size), *old_image = malloc(cfg_part->size);
    if (!new_image || !old_image) {
        free(new_image);
        free(old_image);
        return reply(req, "500 Internal Server Error", "out of memory\n");
    }
    uint8_t *write_position = new_image;
    const char *failure_status = NULL, *failure_message = NULL;
    if (receive(req, cfg_sink, &write_position) != ESP_OK) {
        failure_status = "500 Internal Server Error";
        failure_message = "upload failed\n";
    } else if (esp_partition_read(cfg_part, 0, old_image, cfg_part->size) != ESP_OK) {
        failure_status = "500 Internal Server Error";
        failure_message = "cannot read the cfg partition\n";
    } else if (cfg_flash(cfg_part, new_image) != ESP_OK) {
        cfg_flash(cfg_part, old_image);
        failure_status = "500 Internal Server Error";
        failure_message = "cfg partition write failed (old settings restored)\n";
    } else if (!cfg_image_valid()) {
        // not a settings image, or one without a usable ota_pass: the CLU would be left without OTA
        cfg_flash(cfg_part, old_image);
        failure_status = "400 Bad Request";
        failure_message = "not a valid cfg image with an ota_pass of 8..64 bytes (old settings restored)\n";
    }
    free(new_image);
    free(old_image);
    if (failure_status) {
        ESP_LOGE(TAG, "settings update failed: %s", failure_message);
        return reply(req, failure_status, failure_message);
    }
    ESP_LOGW(TAG, "settings written to \"%s\", restarting", CFG_PART);
    cors(req);
    httpd_resp_sendstr(req, "OK, restarting\n");
    vTaskDelay(pdMS_TO_TICKS(OTA_REBOOT_DELAY_MS));
    esp_restart();
    return ESP_OK;
}

/** @brief receive() sink: append to the RAM buffer of the settings image. */
static esp_err_t cfg_sink(void *context, const void *data, size_t data_length)
{
    uint8_t **write_position = context;
    memcpy(*write_position, data, data_length);
    *write_position += data_length;
    return ESP_OK;
}

/** @brief Erase the cfg partition, write @p image to it and open it as NVS again. */
static esp_err_t cfg_flash(const esp_partition_t *cfg_part, const void *image)
{
    nvs_flash_deinit_partition(CFG_PART); // clu_state may have it open
    esp_err_t err = esp_partition_erase_range(cfg_part, 0, cfg_part->size);
    if (err == ESP_OK) {
        err = esp_partition_write(cfg_part, 0, image, cfg_part->size);
    }
    nvs_flash_init_partition(CFG_PART); // a bad image fails here and in cfg_image_valid()
    return err;
}

/** @brief The cfg partition is valid NVS with an ota_pass the HTTP server would accept. */
static bool cfg_image_valid(void)
{
    nvs_handle_t nvs_handle;
    if (nvs_open_from_partition(CFG_PART, CFG_PART, NVS_READONLY, &nvs_handle) != ESP_OK) {
        return false;
    }
    size_t value_size = 0; // with the terminating NUL
    esp_err_t err = nvs_get_str(nvs_handle, CFG_PASS_KEY, NULL, &value_size);
    nvs_close(nvs_handle);
    return err == ESP_OK && value_size - 1 >= OTA_PASS_MIN && value_size - 1 <= OTA_PASS_MAX;
}

/**
 * @brief GET /log: authenticate, then stream the log (history first) from a task of its own, so the
 * server stays free for /ota and /cfg. One viewer at a time: a new one ends the previous stream.
 */
static esp_err_t log_get(httpd_req_t *req)
{
    if (!authorized(req)) {
        ESP_LOGW(TAG, "log refused: wrong or missing password");
        vTaskDelay(pdMS_TO_TICKS(OTA_FAIL_DELAY_MS));
        return reply(req, "401 Unauthorized", "wrong or missing password\n");
    }
    log_stream_t *stream = malloc(sizeof *stream);
    if (!stream) {
        return reply(req, "500 Internal Server Error", "out of memory\n");
    }
    if (!clu_telnet_reader_start(&stream->read_position)) {
        free(stream);
        return reply(req, "404 Not Found", "log not captured (CLU_TELNET off)\n");
    }
    if (httpd_req_async_handler_begin(req, &stream->request) != ESP_OK) {
        free(stream);
        return reply(req, "500 Internal Server Error", "out of memory\n");
    }
    stream->viewer = ++s_log_viewer;
    if (xTaskCreate(log_stream_task, "ota_log", LOG_TASK_STACK, stream, 2, NULL) != pdPASS) {
        reply(stream->request, "500 Internal Server Error", "out of memory\n");
        httpd_req_async_handler_complete(stream->request);
        free(stream);
    }
    return ESP_OK; // the async copy owns the connection now: it must stay open
}

/**
 * @brief Stream the log as a chunked text/plain response until the viewer goes away or a newer
 * one starts (then the response ends cleanly, so the viewer knows not to reconnect).
 */
static void log_stream_task(void *context)
{
    log_stream_t *stream = context;
    httpd_req_t *req = stream->request;
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    cors(req);
    ESP_LOGI(TAG, "log stream opened");
    char chunk[LOG_CHUNK];
    bool connected = true;
    int idle_ms = 0;
    while (connected && stream->viewer == s_log_viewer) {
        size_t chunk_length = clu_telnet_read(&stream->read_position, chunk, sizeof chunk);
        if (chunk_length) {
            connected = httpd_resp_send_chunk(req, chunk, (ssize_t)chunk_length) == ESP_OK;
            idle_ms = 0;
        } else if (idle_ms >= LOG_KEEPALIVE_MS) {
            connected = httpd_resp_send_chunk(req, "", 1) == ESP_OK; // the NUL byte: the viewer drops it
            idle_ms = 0;
        } else {
            vTaskDelay(pdMS_TO_TICKS(LOG_POLL_MS));
            idle_ms += LOG_POLL_MS;
        }
    }
    if (connected) {
        httpd_resp_send_chunk(req, NULL, 0); // a newer viewer took over: end the response
    }
    httpd_handle_t server = req->handle;
    int socket_fd = httpd_req_to_sockfd(req);
    httpd_req_async_handler_complete(req);
    if (!connected) {
        httpd_sess_trigger_close(server, socket_fd); // half-sent response: the connection is unusable
    }
    ESP_LOGI(TAG, "log stream %s", connected ? "replaced by a newer one" : "closed");
    free(stream);
    vTaskDelete(NULL);
}
