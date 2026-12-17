// Host tests for network updates (clu_ota.c, included: auth, base64 and the POST handler are
// static). The HTTP server and the OTA API are fakes: a request is an Authorization header plus a
// body delivered in scripted chunks / timeouts; flash writes are collected in a buffer. The log
// buffer (clu_telnet) is a script of reads; the GET /log task runs inline in xTaskCreate.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../components/clu_ota/clu_ota.c"

static int failures;

static void check(const char *name, int cond)
{
    printf("%s %s\n", cond ? "ok  " : "FAIL", name);
    failures += !cond;
}

// ---------------------------------------------------------------- fake HTTP server
static httpd_config_t s_hc;
static esp_err_t s_start_rc = ESP_OK;
static httpd_uri_t s_uris[8], s_uri, s_cfg_uri, s_log_uri; // all registered; POST /ota, POST /cfg, GET /log
static int s_nuris;
esp_err_t httpd_start(httpd_handle_t *h, const httpd_config_t *c)
{
    s_hc = *c;
    *h = (httpd_handle_t)1;
    return s_start_rc;
}
esp_err_t httpd_register_uri_handler(httpd_handle_t h, const httpd_uri_t *u)
{
    s_uris[s_nuris++] = *u;
    if (u->method == HTTP_POST) (!strcmp(u->uri, "/cfg") ? &s_cfg_uri : &s_uri)[0] = *u;
    if (u->method == HTTP_GET && !strcmp(u->uri, "/log")) s_log_uri = *u;
    return ESP_OK;
}

static const char *s_auth;      // Authorization header, NULL = absent
static const char *s_body;      // request body
static size_t s_body_pos, s_body_size; // s_body_size 0 = NUL-terminated text
static int s_script[16], s_nscript; // per recv call: >0 = max bytes, HTTPD_SOCK_ERR_* = error
static int s_recv_calls;
esp_err_t httpd_req_get_hdr_value_str(httpd_req_t *r, const char *field, char *val, size_t len)
{
    if (!s_auth || strcmp(field, "Authorization")) {
        return ESP_FAIL;
    }
    if (strlen(s_auth) >= len) {
        return ESP_ERR_INVALID_ARG; // ESP_ERR_HTTPD_RESULT_TRUNC
    }
    strcpy(val, s_auth);
    return ESP_OK;
}
int httpd_req_recv(httpd_req_t *r, char *buf, size_t len)
{
    int step = s_recv_calls < s_nscript ? s_script[s_recv_calls] : (int)len;
    s_recv_calls++;
    if (step <= 0) {
        return step;
    }
    size_t avail = (s_body_size ? s_body_size : strlen(s_body)) - s_body_pos;
    size_t n = (size_t)step < len ? (size_t)step : len;
    n = n < avail ? n : avail;
    memcpy(buf, s_body + s_body_pos, n);
    s_body_pos += n;
    return (int)n;
}
static char s_status[64], s_resp[256], s_www[64], s_acao[128], s_hdrs[512], s_type[64];
static char s_page[8192];
static int s_chunks_end, s_chunk_calls, s_chunk_fail_at, s_keepalives; // s_chunk_fail_at: Nth call fails (1-based)
esp_err_t httpd_resp_set_status(httpd_req_t *r, const char *st)
{
    strcpy(s_status, st);
    return ESP_OK;
}
esp_err_t httpd_resp_set_hdr(httpd_req_t *r, const char *f, const char *v)
{
    if (!strcmp(f, "WWW-Authenticate")) strcpy(s_www, v);
    if (!strcmp(f, "Access-Control-Allow-Origin")) strcpy(s_acao, v);
    strcat(s_hdrs, f);
    strcat(s_hdrs, ";");
    return ESP_OK;
}
esp_err_t httpd_resp_send(httpd_req_t *r, const char *b, ssize_t n)
{
    if (b) strncat(s_resp, b, (size_t)n);
    return ESP_OK;
}
esp_err_t httpd_resp_send_chunk(httpd_req_t *r, const char *b, ssize_t n)
{
    if (++s_chunk_calls == s_chunk_fail_at) {
        return ESP_FAIL;
    }
    if (b && n == 1 && !b[0]) {
        s_keepalives++;
        return ESP_OK;
    }
    if (!b) {
        s_chunks_end++;
        return ESP_OK;
    }
    strncat(s_page, b, n == HTTPD_RESP_USE_STRLEN ? strlen(b) : (size_t)n);
    return ESP_OK;
}
esp_err_t httpd_resp_set_type(httpd_req_t *r, const char *t)
{
    strcpy(s_type, t);
    return ESP_OK;
}
esp_err_t httpd_resp_sendstr(httpd_req_t *r, const char *s)
{
    strcat(s_resp, s);
    return ESP_OK;
}

// async requests (GET /log): the copy is a static; the stream task runs inline
static httpd_req_t s_async_req;
static esp_err_t s_async_rc;
static int s_async_begins, s_async_completes, s_trigger_closes, s_task_deletes;
static BaseType_t s_task_create_rc = pdPASS;
esp_err_t httpd_req_async_handler_begin(httpd_req_t *r, httpd_req_t **out)
{
    s_async_begins++;
    if (s_async_rc != ESP_OK) return s_async_rc;
    s_async_req = *r;
    *out = &s_async_req;
    return ESP_OK;
}
esp_err_t httpd_req_async_handler_complete(httpd_req_t *r) { s_async_completes++; return ESP_OK; }
int httpd_req_to_sockfd(httpd_req_t *r) { return 9; }
esp_err_t httpd_sess_trigger_close(httpd_handle_t h, int fd) { s_trigger_closes++; return ESP_OK; }
BaseType_t xTaskCreate(void (*fn)(void *), const char *name, uint32_t stack, void *arg, UBaseType_t prio, TaskHandle_t *h)
{
    if (s_task_create_rc != pdPASS) return s_task_create_rc;
    fn(arg);
    return pdPASS;
}
void vTaskDelete(TaskHandle_t t) { s_task_deletes++; }

// ---------------------------------------------------------------- fake log buffer (clu_telnet)
static bool s_log_captured = true;
static const char *s_log_reads[8]; // per read call: new text, NULL = nothing new
static int s_log_read_calls, s_log_takeover_at; // read call (1-based) during which a newer viewer starts
bool clu_telnet_reader_start(uint64_t *read_position)
{
    *read_position = 0;
    return s_log_captured;
}
size_t clu_telnet_read(uint64_t *read_position, char *destination, size_t capacity)
{
    int call = s_log_read_calls++;
    if (call + 1 == s_log_takeover_at || call > 1000) s_log_viewer++; // > 1000: a test that never ends
    const char *text = call < 8 ? s_log_reads[call] : NULL;
    if (!text) return 0;
    size_t text_length = strlen(text);
    memcpy(destination, text, text_length);
    *read_position += text_length;
    return text_length;
}

// ---------------------------------------------------------------- fake OTA / system
static esp_partition_t s_part = {.label = "ota_1", .size = 64};
static const esp_partition_t s_running = {.label = "ota_0", .size = 64};
static bool s_have_part = true;
static esp_err_t s_begin_rc, s_write_rc, s_end_rc, s_desc_rc, s_boot_rc, s_state_rc, s_valid_rc;
static char s_flash[256];
static size_t s_flash_len;
static int s_aborts, s_restarts, s_valid_calls;
static uint32_t s_delayed;
static esp_ota_img_states_t s_state = ESP_OTA_IMG_VALID;
static esp_app_desc_t s_new_desc = {.version = "2.0.0", .project_name = "opengr8on_clu_esp32"};
static esp_app_desc_t s_run_desc = {.version = "1.0.0", .project_name = "opengr8on_clu_esp32"};
static const esp_partition_t *s_boot;

const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *s) { return s_have_part ? &s_part : NULL; }
const esp_partition_t *esp_ota_get_running_partition(void) { return &s_running; }
esp_err_t esp_ota_begin(const esp_partition_t *p, size_t size, esp_ota_handle_t *h)
{
    s_flash_len = 0;
    *h = 7;
    return s_begin_rc;
}
esp_err_t esp_ota_write(esp_ota_handle_t h, const void *d, size_t n)
{
    if (s_write_rc == ESP_OK) {
        if (s_flash_len + n <= sizeof s_flash) memcpy(s_flash + s_flash_len, d, n); // big images: counted only
        s_flash_len += n;
    }
    return s_write_rc;
}
esp_err_t esp_ota_end(esp_ota_handle_t h) { return s_end_rc; }
esp_err_t esp_ota_abort(esp_ota_handle_t h) { s_aborts++; return ESP_OK; }
esp_err_t esp_ota_set_boot_partition(const esp_partition_t *p)
{
    if (s_boot_rc == ESP_OK) s_boot = p;
    return s_boot_rc;
}
esp_err_t esp_ota_get_partition_description(const esp_partition_t *p, esp_app_desc_t *d)
{
    if (s_desc_rc == ESP_OK) *d = s_new_desc;
    return s_desc_rc;
}
esp_err_t esp_ota_get_state_partition(const esp_partition_t *p, esp_ota_img_states_t *st)
{
    *st = s_state;
    return p == &s_running ? s_state_rc : ESP_FAIL;
}
esp_err_t esp_ota_mark_app_valid_cancel_rollback(void) { s_valid_calls++; return s_valid_rc; }
const esp_app_desc_t *esp_app_get_description(void) { return &s_run_desc; }
void vTaskDelay(TickType_t t) { s_delayed += t; }
void esp_restart(void) { s_restarts++; }

// "cfg" partition: 32 bytes of flash. Fake NVS content: byte 0 = length of the ota_pass string, 0 = none.
static esp_partition_t s_cfg_part = {.label = "cfg", .size = 32};
static bool s_have_cfg = true;
static uint8_t s_cfg_flash[32];
static esp_err_t s_cfg_read_rc, s_cfg_erase_rc, s_cfg_write_rc, s_nvs_init_rc;
static int s_cfg_write_calls, s_nvs_deinits, s_nvs_inits, s_cfg_write_fail_at; // fail the Nth write (1-based), 0 = never
const esp_partition_t *esp_partition_find_first(esp_partition_type_t t, esp_partition_subtype_t st, const char *label)
{
    return s_have_cfg && t == ESP_PARTITION_TYPE_DATA && st == ESP_PARTITION_SUBTYPE_DATA_NVS && !strcmp(label, "cfg")
               ? &s_cfg_part : NULL;
}
esp_err_t esp_partition_read(const esp_partition_t *p, size_t off, void *dst, size_t n)
{
    if (s_cfg_read_rc == ESP_OK) memcpy(dst, s_cfg_flash + off, n);
    return s_cfg_read_rc;
}
esp_err_t esp_partition_erase_range(const esp_partition_t *p, size_t off, size_t n)
{
    if (s_cfg_erase_rc == ESP_OK) memset(s_cfg_flash + off, 0xFF, n);
    return s_cfg_erase_rc;
}
esp_err_t esp_partition_write(const esp_partition_t *p, size_t off, const void *src, size_t n)
{
    if (++s_cfg_write_calls == s_cfg_write_fail_at) return ESP_FAIL;
    if (s_cfg_write_rc == ESP_OK) memcpy(s_cfg_flash + off, src, n);
    return s_cfg_write_rc;
}
esp_err_t nvs_flash_deinit_partition(const char *part) { s_nvs_deinits++; return ESP_OK; }
esp_err_t nvs_flash_init_partition(const char *part) { s_nvs_inits++; return s_nvs_init_rc; }
esp_err_t nvs_open_from_partition(const char *part, const char *ns, nvs_open_mode_t mode, nvs_handle_t *h)
{
    return s_nvs_init_rc == ESP_OK && !strcmp(part, "cfg") && !strcmp(ns, "cfg") && mode == NVS_READONLY ? ESP_OK : ESP_FAIL;
}
void nvs_close(nvs_handle_t h) {}
esp_err_t nvs_get_str(nvs_handle_t h, const char *key, char *v, size_t *len)
{
    if (strcmp(key, "ota_pass") || !s_cfg_flash[0] || s_cfg_flash[0] == 0xFF) return ESP_ERR_NVS_NOT_FOUND;
    *len = (size_t)s_cfg_flash[0] + 1;
    return ESP_OK;
}

// Confirmation timer and restart hook: the test fires them itself.
static int64_t s_uptime_us;
int64_t esp_timer_get_time(void) { return s_uptime_us; }
static esp_timer_create_args_t s_timer_args;
static esp_err_t s_timer_create_rc;
static uint64_t s_timer_delay_us;
static int s_timer_creates;
esp_err_t esp_timer_create(const esp_timer_create_args_t *a, esp_timer_handle_t *h)
{
    s_timer_creates++;
    if (s_timer_create_rc != ESP_OK) return s_timer_create_rc;
    s_timer_args = *a;
    *h = (esp_timer_handle_t)&s_timer_args;
    return ESP_OK;
}
esp_err_t esp_timer_start_once(esp_timer_handle_t h, uint64_t us) { s_timer_delay_us = us; return ESP_OK; }
static shutdown_handler_t s_shutdown_handler;
esp_err_t esp_register_shutdown_handler(shutdown_handler_t h) { s_shutdown_handler = h; return ESP_OK; }

/** @brief Forget an armed confirmation, as after a reboot. */
static void confirm_reset(void)
{
    s_confirm_timer = NULL;
    s_shutdown_handler = NULL;
    s_timer_creates = 0;
    s_valid_calls = 0;
}

// ---------------------------------------------------------------- helpers
// "Basic " + base64("ota:secret123")
#define GOOD "Basic b3RhOnNlY3JldDEyMw=="

static esp_err_t post_to(esp_err_t (*handler)(httpd_req_t *), const char *auth, const char *body, size_t content_len)
{
    s_auth = auth;
    s_body = body;
    s_body_pos = 0;
    s_recv_calls = 0;
    s_status[0] = s_resp[0] = s_www[0] = s_acao[0] = s_hdrs[0] = 0;
    s_delayed = 0;
    s_restarts = s_aborts = 0;
    s_boot = NULL;
    httpd_req_t r = {.content_len = content_len};
    esp_err_t rc = handler(&r);
    s_nscript = 0;
    return rc;
}

static esp_err_t post(const char *auth, const char *body, size_t content_len)
{
    return post_to(s_uri.handler, auth, body, content_len);
}

static esp_err_t post_cfg(const char *auth, const char *body, size_t content_len)
{
    s_cfg_write_calls = s_nvs_deinits = s_nvs_inits = 0;
    s_body_size = content_len; // binary images: may contain NUL bytes
    esp_err_t rc = post_to(s_cfg_uri.handler, auth, body, content_len);
    s_body_size = 0;
    return rc;
}

static bool auth_with(const char *hdr) { return post(hdr, "x", 1) == ESP_OK; }

/** GET /log with @p auth; the log reads come from s_log_reads (reset afterwards). */
static esp_err_t get_log(const char *auth)
{
    s_page[0] = s_type[0] = 0;
    s_chunk_calls = s_chunks_end = s_keepalives = s_log_read_calls = 0;
    s_async_begins = s_async_completes = s_trigger_closes = s_task_deletes = 0;
    esp_err_t rc = post_to(s_log_uri.handler, auth, "", 0);
    memset(s_log_reads, 0, sizeof s_log_reads);
    s_chunk_fail_at = s_log_takeover_at = 0;
    return rc;
}

int main(void)
{
    // ---- start
    check("no password: OTA off, no server", !clu_ota_start(&(clu_ota_cfg_t){.port = 8080}) && !s_uri.handler);
    check("empty password: OTA off", !clu_ota_start(&(clu_ota_cfg_t){.port = 8080, .password = ""}));
    check("password shorter than 8: OTA off", !clu_ota_start(&(clu_ota_cfg_t){.port = 8080, .password = "short"}));
    char longp[66];
    memset(longp, 'p', 65);
    longp[65] = 0;
    check("password longer than 64: OTA off", !clu_ota_start(&(clu_ota_cfg_t){.port = 8080, .password = longp}));
    s_start_rc = ESP_FAIL;
    check("HTTP server failure: OTA off", !clu_ota_start(&(clu_ota_cfg_t){.port = 8080, .password = "secret123"}) &&
                                              !s_uri.handler);
    s_start_rc = ESP_OK;
    char longo[200];
    memset(longo, 'o', 199);
    longo[199] = 0;
    s_nuris = 0;
    check("valid password, CORS origin too long: server on, no CORS",
          clu_ota_start(&(clu_ota_cfg_t){.port = 8080, .password = "secret123", .cors_origin = longo}) &&
              !s_origin[0]);
    s_nuris = 0;
    check("valid password: server on the port, POST /ota + OPTIONS /ota + GET / + POST /cfg + OPTIONS /cfg + "
          "GET /log + OPTIONS /log registered, a socket to spare for the log stream",
          clu_ota_start(&(clu_ota_cfg_t){.port = 8080, .password = "secret123"}) && s_hc.server_port == 8080 &&
              s_hc.max_open_sockets == 3 && s_hc.max_uri_handlers == 7 && s_hc.lru_purge_enable &&
              s_uri.method == HTTP_POST && !strcmp(s_uri.uri, "/ota") && s_uri.handler == ota_post &&
              s_nuris == 7 && s_uris[5].method == HTTP_GET && !strcmp(s_uris[5].uri, "/log") &&
              s_uris[5].handler == log_get && s_uris[6].method == HTTP_OPTIONS && !strcmp(s_uris[6].uri, "/log") &&
              s_uris[6].handler == ota_options && s_uris[3].method == HTTP_POST && !strcmp(s_uris[3].uri, "/cfg") &&
              s_cfg_uri.handler == cfg_post && s_uris[4].method == HTTP_OPTIONS && !strcmp(s_uris[4].uri, "/cfg") &&
              s_uris[4].handler == ota_options && s_uris[1].method == HTTP_OPTIONS && s_uris[1].handler == ota_options &&
              s_uris[2].method == HTTP_GET && !strcmp(s_uris[2].uri, "/") && s_uris[2].handler == ota_page);

    // ---- page and preflight
    httpd_req_t gr = {0};
    strcpy(s_run_desc.version, "v1<2>x&y\"z");
    check("GET /: HTML page with the escaped running version, not cached",
          ota_page(&gr) == ESP_OK && !strcmp(s_type, "text/html; charset=utf-8") && strstr(s_hdrs, "Cache-Control;") &&
              strstr(s_page, "Running: <b>v1?2?x?y?z</b>") && strstr(s_page, "fetch") == NULL &&
              strstr(s_page, "'/ota'") && strstr(s_page, "'/cfg'") && strstr(s_page, "12288") && s_chunks_end == 1);
    strcpy(s_run_desc.version, "1.0.0");
    s_hdrs[0] = s_resp[0] = s_status[0] = 0;
    check("OPTIONS without CORS origin: 204, no CORS headers",
          ota_options(&gr) == ESP_OK && !strcmp(s_status, "204 No Content") && !s_hdrs[0]);
    s_nuris = 0;
    clu_ota_start(&(clu_ota_cfg_t){.port = 8080, .password = "secret123", .cors_origin = "https://example.github.io"});
    s_hdrs[0] = s_acao[0] = 0;
    check("OPTIONS with CORS origin: origin, GET + POST, Authorization + Content-Type, private network allowed",
          ota_options(&gr) == ESP_OK && !strcmp(s_acao, "https://example.github.io") &&
              !strcmp(s_hdrs, "Access-Control-Allow-Origin;Vary;Access-Control-Allow-Methods;"
                              "Access-Control-Allow-Headers;Access-Control-Allow-Private-Network;"
                              "Access-Control-Max-Age;"));

    // ---- authentication
    check("no Authorization header: 401 readable cross-origin, no browser login dialog, 2 s penalty, nothing written",
          post(NULL, "abc", 3) == ESP_FAIL && !strcmp(s_status, "401 Unauthorized") && !s_www[0] &&
              !strcmp(s_acao, "https://example.github.io") && s_delayed == OTA_FAIL_DELAY_MS && s_recv_calls == 0);
    check("password check by the page (empty body, right password): 411, nothing written",
          post(GOOD, "", 0) == ESP_FAIL && !strncmp(s_status, "411", 3) && s_recv_calls == 0);
    check("wrong password (ota:secret124): 401", !auth_with("Basic b3RhOnNlY3JldDEyNA=="));
    check("password prefix (ota:secret12): 401", !auth_with("Basic b3RhOnNlY3JldDEy"));
    check("longer password (ota:secret1234): 401", !auth_with("Basic b3RhOnNlY3JldDEyMzQ="));
    check("not Basic (Bearer): 401", !auth_with("Bearer b3RhOnNlY3JldDEyMw=="));
    check("malformed base64: 401", !auth_with("Basic b3Rh*nNlY3JldDEyMw=="));
    check("data after padding: 401", !auth_with("Basic b3Rh=nNl"));
    check("too much padding: 401", !auth_with("Basic b3RhOg==="));
    check("no colon (base64 'secret123'): 401", !auth_with("Basic c2VjcmV0MTIz"));
    check("empty credentials: 401", !auth_with("Basic "));
    char huge[300] = "Basic ";
    memset(huge + 6, 'Q', 250);
    check("header too long for the buffer: 401", !auth_with(huge));
    char big[200] = "Basic ";
    memset(big + 6, 'Q', 184);
    check("credentials longer than the decode buffer: 401", !auth_with(big));
    check("user name ignored, lower-case scheme (basic :secret123): accepted",
          auth_with("basic OnNlY3JldDEyMw==") && s_restarts == 1);

    // ---- upload
    s_nscript = 3;
    s_script[0] = 5;
    s_script[1] = HTTPD_SOCK_ERR_TIMEOUT;
    s_script[2] = 100;
    check("good upload: chunks (timeout retried) written, boot partition set, 200, restart after the reply",
          post(GOOD, "0123456789abcdef", 16) == ESP_OK && s_flash_len == 16 && !memcmp(s_flash, "0123456789abcdef", 16) &&
              s_boot == &s_part && !s_status[0] && !strcmp(s_resp, "OK, restarting\n") && s_restarts == 1 &&
              !strcmp(s_acao, "https://example.github.io") &&
              s_delayed == OTA_REBOOT_DELAY_MS && !s_aborts);

    s_have_part = false;
    check("no OTA partition: 500", post(GOOD, "x", 1) == ESP_FAIL && !strncmp(s_status, "500", 3) && !s_restarts);
    s_have_part = true;
    check("no Content-Length / empty body: 411", post(GOOD, "", 0) == ESP_FAIL && !strncmp(s_status, "411", 3));
    check("image larger than the slot: 413, nothing written",
          post(GOOD, "x", 65) == ESP_FAIL && !strncmp(s_status, "413", 3) && s_recv_calls == 0);

    s_begin_rc = ESP_FAIL;
    check("esp_ota_begin failure: 500", post(GOOD, "x", 1) == ESP_FAIL && !strncmp(s_status, "500", 3) && !s_aborts);
    s_begin_rc = ESP_OK;

    s_nscript = 3;
    s_script[0] = s_script[1] = s_script[2] = HTTPD_SOCK_ERR_TIMEOUT;
    check("three receive timeouts in a row: aborted, 500",
          post(GOOD, "abcd", 4) == ESP_FAIL && s_aborts == 1 && !strncmp(s_status, "500", 3) && !s_boot);
    s_nscript = 2;
    s_script[0] = 2;
    s_script[1] = HTTPD_SOCK_ERR_FAIL;
    check("connection lost mid-upload: aborted", post(GOOD, "abcd", 4) == ESP_FAIL && s_aborts == 1 && !s_restarts);
    check("body shorter than Content-Length (peer closed): aborted",
          post(GOOD, "ab", 4) == ESP_FAIL && s_aborts == 1);

    s_write_rc = ESP_FAIL;
    check("flash write failure: aborted, 500", post(GOOD, "abcd", 4) == ESP_FAIL && s_aborts == 1 && !s_boot);
    s_write_rc = ESP_OK;

    s_end_rc = ESP_ERR_OTA_VALIDATE_FAILED;
    check("image fails verification: 400, not booted",
          post(GOOD, "abcd", 4) == ESP_FAIL && !strncmp(s_status, "400", 3) && strstr(s_resp, "-ota.bin") && !s_boot);
    s_end_rc = ESP_OK;

    strcpy(s_new_desc.project_name, "other_project");
    check("another project's firmware: 400, not booted",
          post(GOOD, "abcd", 4) == ESP_FAIL && !strcmp(s_resp, "not OpenGr8on CLU firmware\n") && !s_boot);
    strcpy(s_new_desc.project_name, "opengr8on_clu_esp32");
    s_desc_rc = ESP_FAIL;
    check("unreadable image description: 400", post(GOOD, "abcd", 4) == ESP_FAIL && !s_boot);
    s_desc_rc = ESP_OK;

    s_boot_rc = ESP_FAIL;
    check("boot partition not set: 500, no restart",
          post(GOOD, "abcd", 4) == ESP_FAIL && !strncmp(s_status, "500", 3) && !s_restarts);
    s_boot_rc = ESP_OK;

    // large upload: many 4 KB buffers, progress logged every 256 KB
    s_part.size = 1 << 20;
    size_t isz = 600 * 1024;
    char *img = malloc(isz + 1);
    memset(img, 'z', isz);
    img[isz] = 0;
    check("600 KB image: received in 4 KB reads, all written, restart",
          post(GOOD, img, isz) == ESP_OK && s_flash_len == isz && s_recv_calls == (int)(isz / OTA_BUF) &&
              s_restarts == 1);
    free(img);

    // ---- log stream (GET /log); the CORS origin is still set
    check("GET /log without a password: 401, 2 s penalty, no stream",
          get_log(NULL) == ESP_FAIL && !strncmp(s_status, "401", 3) && s_delayed == OTA_FAIL_DELAY_MS && !s_async_begins);
    s_log_captured = false;
    check("log not captured (CLU_TELNET off): 404, no stream",
          get_log(GOOD) == ESP_FAIL && !strncmp(s_status, "404", 3) && !s_async_begins);
    s_log_captured = true;
    s_async_rc = ESP_ERR_NO_MEM;
    check("no async request copy: 500", get_log(GOOD) == ESP_FAIL && !strncmp(s_status, "500", 3));
    s_async_rc = ESP_OK;
    s_task_create_rc = pdFALSE;
    check("no stream task: 500 on the copy, copy completed, connection kept by the server",
          get_log(GOOD) == ESP_OK && !strncmp(s_status, "500", 3) && s_async_completes == 1 && !s_log_read_calls);
    s_task_create_rc = pdPASS;

    s_log_reads[0] = "boot line\r\n";
    s_log_reads[1] = "second\r\n";
    s_chunk_fail_at = 4; // history, line, keep-alive, the next keep-alive fails
    s_hdrs[0] = s_acao[0] = 0;
    check("log stream: history and new lines as text/plain chunks, not cached, readable cross-origin; "
          "a NUL keep-alive after 2 s idle; send failure closes the connection, task ends",
          get_log(GOOD) == ESP_OK && s_async_begins == 1 && !strcmp(s_page, "boot line\r\nsecond\r\n") &&
              !strcmp(s_type, "text/plain; charset=utf-8") && strstr(s_hdrs, "Cache-Control;") &&
              strstr(s_hdrs, "X-Content-Type-Options;") && !strcmp(s_acao, "https://example.github.io") &&
              s_keepalives == 1 && s_delayed == 2 * LOG_KEEPALIVE_MS && !s_chunks_end && s_trigger_closes == 1 &&
              s_async_completes == 1 && s_task_deletes == 1);

    s_log_reads[0] = "x";
    s_log_reads[1] = "y";
    s_log_takeover_at = 2;
    check("newer viewer: the older stream sends what it read, ends the response cleanly, connection kept",
          get_log(GOOD) == ESP_OK && !strcmp(s_page, "xy") && s_chunks_end == 1 && !s_trigger_closes &&
              s_async_completes == 1 && s_task_deletes == 1);

    // ---- settings update (POST /cfg)
    // images are 32 bytes (the fake partition); byte 0 = ota_pass length in the fake NVS
    static const char CFG_OLD[33] = "\x09" "old-settings-old-settings-xx";
    static const char CFG_NEW[33] = "\x0a" "new-settings-new-settings-xx";
    static const char CFG_NO_PASS[33] = "\x00" "no-ota-pass-no-ota-pass-xxxxx";
    static const char CFG_SHORT_PASS[33] = "\x07" "short-pass-short-pass-xxxxx";
    static const char CFG_LONG_PASS[33] = "\x41" "long-pass-long-pass-xxxxxxxxx";
    memcpy(s_cfg_flash, CFG_OLD, 32);
    check("POST /cfg without a password: 401, 2 s penalty, flash untouched",
          post_cfg(NULL, CFG_NEW, 32) == ESP_FAIL && !strncmp(s_status, "401", 3) && s_delayed == OTA_FAIL_DELAY_MS &&
              !s_cfg_write_calls && !memcmp(s_cfg_flash, CFG_OLD, 32));
    s_have_cfg = false;
    check("no cfg partition: 404", post_cfg(GOOD, CFG_NEW, 32) == ESP_FAIL && !strncmp(s_status, "404", 3));
    s_have_cfg = true;
    check("image of the wrong size: 400 naming the size, nothing read",
          post_cfg(GOOD, CFG_NEW, 31) == ESP_FAIL && !strncmp(s_status, "400", 3) && strstr(s_resp, "exactly 32 bytes") &&
              s_recv_calls == 0 && !s_cfg_write_calls);
    check("empty body: 400", post_cfg(GOOD, "", 0) == ESP_FAIL && !strncmp(s_status, "400", 3));
    check("good image: partition replaced (NVS closed, erased, written, reopened), 200, restart after the reply",
          post_cfg(GOOD, CFG_NEW, 32) == ESP_OK && !memcmp(s_cfg_flash, CFG_NEW, 32) && s_cfg_write_calls == 1 &&
              s_nvs_deinits == 1 && s_nvs_inits == 1 && !s_status[0] && !strcmp(s_resp, "OK, restarting\n") &&
              s_restarts == 1 && s_delayed == OTA_REBOOT_DELAY_MS && !strcmp(s_acao, "https://example.github.io"));
    memcpy(s_cfg_flash, CFG_OLD, 32);
    s_nscript = 2;
    s_script[0] = 10;
    s_script[1] = HTTPD_SOCK_ERR_FAIL;
    check("upload interrupted: 500, flash untouched, no restart",
          post_cfg(GOOD, CFG_NEW, 32) == ESP_FAIL && !strncmp(s_status, "500", 3) && !s_cfg_write_calls &&
              !memcmp(s_cfg_flash, CFG_OLD, 32) && !s_restarts);
    s_cfg_read_rc = ESP_FAIL;
    check("old settings unreadable: 500, flash untouched",
          post_cfg(GOOD, CFG_NEW, 32) == ESP_FAIL && !strncmp(s_status, "500", 3) && !s_cfg_write_calls &&
              !memcmp(s_cfg_flash, CFG_OLD, 32));
    s_cfg_read_rc = ESP_OK;
    const char *bad_images[] = {CFG_NO_PASS, CFG_SHORT_PASS, CFG_LONG_PASS};
    const char *bad_names[] = {"no ota_pass", "ota_pass shorter than 8", "ota_pass longer than 64"};
    for (size_t i = 0; i < 3; i++) {
        char name[96];
        snprintf(name, sizeof name, "image with %s: 400, old settings written back, no restart", bad_names[i]);
        check(name, post_cfg(GOOD, bad_images[i], 32) == ESP_FAIL && !strncmp(s_status, "400", 3) &&
                        strstr(s_resp, "old settings restored") && !memcmp(s_cfg_flash, CFG_OLD, 32) &&
                        s_cfg_write_calls == 2 && !s_restarts);
    }
    s_nvs_init_rc = ESP_FAIL;
    check("image that is not NVS (reopening fails): 400, old settings written back",
          post_cfg(GOOD, CFG_NEW, 32) == ESP_FAIL && !strncmp(s_status, "400", 3) && !memcmp(s_cfg_flash, CFG_OLD, 32) &&
              s_cfg_write_calls == 2 && !s_restarts);
    s_nvs_init_rc = ESP_OK;
    s_cfg_write_fail_at = 1;
    check("flash write failure: 500, old settings written back, no restart",
          post_cfg(GOOD, CFG_NEW, 32) == ESP_FAIL && !strncmp(s_status, "500", 3) && !memcmp(s_cfg_flash, CFG_OLD, 32) &&
              s_cfg_write_calls == 2 && !s_restarts);
    s_cfg_write_fail_at = 0;
    check("password check by the page for /cfg: wrong password (ota:secret124): 401",
          post_cfg("Basic b3RhOnNlY3JldDEyNA==", CFG_NEW, 32) == ESP_FAIL && !strncmp(s_status, "401", 3) &&
              !s_cfg_write_calls);

    // ---- rollback confirmation
    confirm_reset();
    s_state = ESP_OTA_IMG_PENDING_VERIFY;
    s_uptime_us = 10 * 1000000LL;
    clu_ota_confirm();
    check("fresh image, network up at 10 s: not valid yet, timer for the remaining 50 s",
          s_valid_calls == 0 && s_timer_creates == 1 && s_timer_delay_us == 50 * 1000000ULL && s_shutdown_handler);
    clu_ota_confirm();
    check("next IP event: already armed", s_timer_creates == 1 && s_valid_calls == 0);
    s_timer_args.callback(s_timer_args.arg);
    check("60 s uptime: marked valid", s_valid_calls == 1);
    s_state = ESP_OTA_IMG_VALID;
    s_shutdown_handler();
    check("restart after the confirmation: untouched", s_valid_calls == 1);

    confirm_reset();
    s_state = ESP_OTA_IMG_PENDING_VERIFY;
    clu_ota_confirm();
    s_shutdown_handler();
    check("restart on purpose before 60 s (OM reset): marked valid", s_valid_calls == 1);

    confirm_reset();
    s_uptime_us = 70 * 1000000LL;
    clu_ota_confirm();
    check("network up only after 60 s: marked valid at once", s_valid_calls == 1 && s_timer_creates == 0);

    confirm_reset();
    s_uptime_us = 10 * 1000000LL;
    s_timer_create_rc = ESP_ERR_NO_MEM;
    clu_ota_confirm();
    check("no timer: marked valid at once (never rolls back a working image)", s_valid_calls == 1);
    s_timer_create_rc = ESP_OK;

    confirm_reset();
    s_state = ESP_OTA_IMG_VALID;
    clu_ota_confirm();
    check("already valid: untouched, nothing armed", s_valid_calls == 0 && s_timer_creates == 0 && !s_shutdown_handler);
    s_state = ESP_OTA_IMG_PENDING_VERIFY;
    s_state_rc = ESP_FAIL;
    clu_ota_confirm();
    check("state unknown (no otadata): untouched", s_valid_calls == 0 && s_timer_creates == 0);
    s_state_rc = ESP_OK;
    s_valid_rc = ESP_FAIL;
    s_uptime_us = 70 * 1000000LL;
    clu_ota_confirm();
    check("mark-valid failure tolerated", s_valid_calls == 1);

    printf("\n%s (%d failures)\n", failures ? "FAILED" : "PASSED", failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
