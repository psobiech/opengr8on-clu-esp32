/**
 * @file fuzz_udp.c
 * @brief libFuzzer harness: the CLU UDP command server (main/udp_server.c, included like test_udp.c),
 * with its security rules as invariants.
 *
 * The cipher passes the bytes through but "decrypts" only under the key the input picks, so the
 * input is the plaintext a holder of that key could send. First byte:
 * - bits 0-1: the key: 0 broadcast, 1 temp, 2 PIN (default_key(PIN) + temp IV), 3 project;
 * - bit 2: the setup window is open; bit 3: the Lua call fails;
 * - bits 4-5: the path: 0 the receive loop (udp_task(): key order, temp / PIN only in the window,
 *   request framing), 1 dispatch() alone on an exact-size heap copy (catches overreads),
 *   2 the input is the called CLU's reply to an outgoing remote call (remote_call()).
 * Checked on every input:
 * - only request frames are answered and every answer is a `resp...` (no CBC padding oracle);
 * - outside the setup window: no re-keying, no IP change, no TFTP opened, and the temp / PIN keys
 *   do nothing at all;
 * - the broadcast key never re-keys, resets or opens TFTP; a key other than project / temp / PIN runs
 *   only checkAlive();
 * - a remote call result is the text after `resp:<ip>:<our session>:` of the reply, or nothing.
 */
#include <errno.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../../main/udp_server.c"
#include "fuzz_check.h"

enum { KEY_BROADCAST = 0, KEY_TEMP = 1, KEY_PIN = 2, KEY_PROJECT = 3 };
enum { PATH_RECEIVE_LOOP = 0, PATH_DISPATCH = 1, PATH_REMOTE_REPLY = 2 };

#define SOCKET_FD 3
#define REMOTE_CLU_IP 0xc0a80133u // 192.168.1.51

/** @brief The current input and what it is allowed to cause. */
static struct {
    int key_class;
    int path;
    bool setup_open;
    bool lua_fails;
    bool request_frame; // the plaintext is framed as a CLU request
    const uint8_t *datagram;
    size_t datagram_length;
    bool datagram_delivered;
    const char *remote_result;
    bool remote_result_posted;
} s_input;

static uint8_t s_selected_key[16];
static jmp_buf s_leave_receive_loop;

static void run_receive_loop(void);
static void run_dispatch(void);
static void run_remote_call(void);
static void reset_state(void);
static bool privileged_key(void);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size == 0) {
        return 0;
    }
    reset_state();
    s_input.key_class = data[0] & 0x03;
    s_input.setup_open = data[0] & 0x04;
    s_input.lua_fails = data[0] & 0x08;
    s_input.path = (data[0] >> 4) % 3;
    s_input.datagram = data + 1;
    s_input.datagram_length = size - 1 > BUF_SZ ? BUF_SZ : size - 1;
    atomic_store(&s_setup_until_us, s_input.setup_open ? INT64_MAX : 0); // closed: past the end of the window

    const clu_cipher_t *keys[] = {broadcast_key(), &g_clu.temp, NULL, &g_clu.project};
    if (s_input.key_class == KEY_PIN) {
        clu_default_key((const uint8_t *)g_clu.pin, s_selected_key);
    } else {
        memcpy(s_selected_key, keys[s_input.key_class]->key, sizeof s_selected_key);
    }
    if (s_input.datagram_length) {
        uint8_t *framing_copy = malloc(s_input.datagram_length);
        memcpy(framing_copy, s_input.datagram, s_input.datagram_length);
        s_input.request_frame = request_frame(framing_copy, s_input.datagram_length);
        free(framing_copy);
    }

    if (s_input.path == PATH_RECEIVE_LOOP) {
        run_receive_loop();
    } else if (s_input.path == PATH_DISPATCH) {
        run_dispatch();
    } else {
        run_remote_call();
    }
    return 0;
}

/** @brief udp_task() on one datagram; the next receive leaves the endless loop. */
static void run_receive_loop(void)
{
    if (setjmp(s_leave_receive_loop) == 0) {
        udp_task(NULL);
    }
}

/** @brief dispatch() as udp_task() calls it, on an exact-size copy (plaintext + the NUL it writes). */
static void run_dispatch(void)
{
    size_t plaintext_length = s_input.datagram_length;
    if (!s_input.request_frame || (!s_input.setup_open && (s_input.key_class == KEY_TEMP || s_input.key_class == KEY_PIN))) {
        return; // udp_task() never gets there
    }
    uint8_t *buffer = malloc(plaintext_length + 1);
    memcpy(buffer, s_input.datagram, plaintext_length);
    clu_cipher_t used = g_clu.project;
    memcpy(used.key, s_selected_key, sizeof used.key);
    struct sockaddr_in from = {.sin_family = AF_INET, .sin_port = htons(1234), .sin_addr.s_addr = inet_addr("192.168.1.50")};
    dispatch(buffer, plaintext_length, &used, s_input.key_class == KEY_PROJECT,
             s_input.key_class == KEY_TEMP || s_input.key_class == KEY_PIN, s_input.key_class == KEY_BROADCAST, &from);
    free(buffer);
}

/** @brief An outgoing remote call (CLUx:execute) answered with the input by the called CLU. */
static void run_remote_call(void)
{
    s_input.key_class = KEY_PROJECT; // CLU to CLU calls use the project key
    memcpy(s_selected_key, g_clu.project.key, sizeof s_selected_key);
    char script[] = "checkAlive()";
    remote_req_t remote_request = {.ip = REMOTE_CLU_IP, .id = 7, .script = script};
    remote_call(SOCKET_FD, &remote_request);
    FUZZ_REQUIRE(s_input.remote_result_posted);
    if (s_input.remote_result) {
        // the session is the first 4 bytes clu_random() gives: 00 01 02 03 -> "03020100" (little endian)
        static const char session_field[] = ":03020100:";
        const char *session_in_reply = s_input.remote_result - (sizeof session_field - 1);
        FUZZ_REQUIRE(s_input.datagram_length >= 5 && memcmp(s_input.datagram, "resp:", 5) == 0);
        FUZZ_REQUIRE(strncasecmp(session_in_reply, session_field, sizeof session_field - 1) == 0);
    }
}

static void reset_state(void)
{
    memset(&s_input, 0, sizeof s_input);
    memset(&g_clu, 0, sizeof g_clu);
    g_clu.sn = 0x12345678;
    strcpy(g_clu.pin, "ABCD1234");
    strcpy(g_clu.mac, "aabbccddeeff");
    memset(g_clu.project.key, 0x11, sizeof g_clu.project.key);
    memset(g_clu.project.iv, 0x22, sizeof g_clu.project.iv);
    memset(g_clu.temp.key, 0x33, sizeof g_clu.temp.key); // differs from the PIN key, so both are told apart
    memset(g_clu.temp.iv, 0x44, sizeof g_clu.temp.iv);
    g_clu.has_temp = true;
    atomic_store(&s_setup_latched, false);
    s_tx_lock = xSemaphoreCreateMutex();
    s_sock = -1;
    host_ticks = 0;
}

/** @brief The key may run any script (project, or temp / PIN inside the window). */
static bool privileged_key(void)
{
    return s_input.key_class != KEY_BROADCAST;
}

// ---------------------------------------------------------------- cipher: pass-through under the picked key

int clu_encrypt(const clu_cipher_t *cipher, const uint8_t *in, size_t len, uint8_t *out, size_t cap)
{
    (void)cipher;
    if (cap < len) {
        return -1;
    }
    memcpy(out, in, len);
    return (int)len;
}

int clu_decrypt(const clu_cipher_t *cipher, const uint8_t *in, size_t len, uint8_t *out, size_t cap)
{
    if (len == 0 || cap < len || memcmp(cipher->key, s_selected_key, sizeof s_selected_key) != 0) {
        return -1;
    }
    memcpy(out, in, len);
    return (int)len;
}

void clu_random(uint8_t *out, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        out[i] = (uint8_t)i;
    }
}

// ---------------------------------------------------------------- the server's effects, checked

clu_state_t g_clu;

void clu_state_save_keys(void)
{
    FUZZ_REQUIRE(s_input.setup_open && s_input.key_class != KEY_BROADCAST);
}

bool clu_net_set_static(clu_net_if_t net_if, const char *ip, const char *gateway)
{
    (void)net_if;
    FUZZ_REQUIRE(s_input.setup_open && strlen(ip) < 16 && strlen(gateway) < 16);
    return true;
}

void clu_net_apply(clu_net_if_t net_if)
{
    (void)net_if;
    FUZZ_REQUIRE(s_input.setup_open);
}

void clu_tftp_enable(bool on, uint32_t peer)
{
    (void)peer;
    FUZZ_REQUIRE(s_input.key_class == KEY_PROJECT && (!on || s_input.setup_open));
}

int clu_diag_write(const char *ip)
{
    (void)ip;
    FUZZ_REQUIRE(s_input.setup_open && s_input.key_class == KEY_PROJECT);
    return 0;
}

void clu_state_write_config_files(void)
{
    FUZZ_REQUIRE(s_input.key_class == KEY_PROJECT);
}

bool tfbus_master_refresh(uint32_t timeout_ms)
{
    (void)timeout_ms;
    FUZZ_REQUIRE(s_input.key_class == KEY_PROJECT);
    return true;
}

esp_err_t clu_lua_call(const char *expr, const char *from_ip, char *out, size_t cap, int timeout_ms)
{
    (void)from_ip, (void)timeout_ms;
    FUZZ_REQUIRE(privileged_key() || strcasecmp(expr, "checkAlive()") == 0);
    FUZZ_REQUIRE(s_input.setup_open || (s_input.key_class != KEY_TEMP && s_input.key_class != KEY_PIN));
    if (s_input.lua_fails) {
        return ESP_ERR_TIMEOUT;
    }
    snprintf(out, cap, "%s", expr); // echo: a long script gives a long answer
    return ESP_OK;
}

bool clu_lua_reload(int timeout_ms)
{
    (void)timeout_ms;
    FUZZ_REQUIRE(privileged_key());
    return true;
}

bool clu_lua_halt(int timeout_ms)
{
    (void)timeout_ms;
    return true;
}

void esp_restart(void)
{
    FUZZ_REQUIRE(privileged_key());
}

clu_lua_state_t clu_lua_state(void)
{
    return CLU_LUA_OK;
}

void clu_lua_post_remote(uint32_t id, const char *result)
{
    FUZZ_REQUIRE(s_input.path == PATH_REMOTE_REPLY && id == 7 && !s_input.remote_result_posted);
    s_input.remote_result_posted = true;
    s_input.remote_result = result;
}

// ---------------------------------------------------------------- network

clu_net_if_t clu_net_if_for(uint32_t peer_be)
{
    (void)peer_be;
    return CLU_NET_ETH;
}

uint32_t clu_net_ip(clu_net_if_t net_if)
{
    (void)net_if;
    return inet_addr("192.168.1.20");
}

uint32_t clu_net_local_ip(uint32_t peer_be)
{
    (void)peer_be;
    return inet_addr("192.168.1.20");
}

int host_socket(int domain, int type, int proto)
{
    (void)domain, (void)type, (void)proto;
    return SOCKET_FD;
}

int host_bind(int sock, const struct sockaddr *address, socklen_t address_length)
{
    (void)sock, (void)address, (void)address_length;
    return 0;
}

int host_setsockopt(int sock, int level, int option, const void *value, socklen_t value_length)
{
    (void)sock, (void)level, (void)option, (void)value, (void)value_length;
    return 0;
}

int host_close(int sock)
{
    (void)sock;
    return 0;
}

/** @brief Every datagram the server sends: an answer to a request, or the remote call's request. */
ssize_t host_sendto(int sock, const void *buf, size_t len, int flags, const struct sockaddr *to, socklen_t to_length)
{
    (void)sock, (void)flags, (void)to, (void)to_length;
    FUZZ_REQUIRE(len <= BUF_SZ + 16);
    if (s_input.path == PATH_REMOTE_REPLY) {
        FUZZ_REQUIRE(len > 4 && memcmp(buf, "req:", 4) == 0);
        return (ssize_t)len;
    }
    FUZZ_REQUIRE(s_input.request_frame && len >= 4 && memcmp(buf, "resp", 4) == 0);
    FUZZ_REQUIRE(s_input.setup_open || (s_input.key_class != KEY_TEMP && s_input.key_class != KEY_PIN));
    return (ssize_t)len;
}

/** @brief The input datagram once (from OM, or from the called CLU); the next receive ends the run. */
ssize_t host_recvfrom(int sock, void *buf, size_t len, int flags, struct sockaddr *from, socklen_t *from_length)
{
    (void)sock, (void)flags;
    if (s_input.datagram_delivered) {
        if (s_input.path == PATH_RECEIVE_LOOP) {
            longjmp(s_leave_receive_loop, 1);
        }
        errno = EBADF;
        return -1;
    }
    s_input.datagram_delivered = true;
    uint32_t sender = s_input.path == PATH_REMOTE_REPLY ? REMOTE_CLU_IP : 0xc0a80132u; // 192.168.1.50
    struct sockaddr_in sender_address = {.sin_family = AF_INET, .sin_port = htons(1234), .sin_addr.s_addr = htonl(sender)};
    memcpy(from, &sender_address, sizeof sender_address);
    *from_length = sizeof sender_address;
    size_t copied = s_input.datagram_length < len ? s_input.datagram_length : len;
    memcpy(buf, s_input.datagram, copied);
    return (ssize_t)copied;
}

// ---------------------------------------------------------------- platform (the other tasks never run here)

int64_t esp_timer_get_time(void)
{
    return 1;
}

esp_err_t gpio_config(const gpio_config_t *config)
{
    (void)config;
    return ESP_OK;
}

int gpio_get_level(gpio_num_t gpio)
{
    (void)gpio;
    return 1;
}

QueueHandle_t xQueueCreate(UBaseType_t length, UBaseType_t item_size)
{
    (void)length, (void)item_size;
    return NULL;
}

BaseType_t xQueueSend(QueueHandle_t queue, const void *item, TickType_t wait)
{
    (void)queue, (void)item, (void)wait;
    return pdFALSE;
}

BaseType_t xQueueReceive(QueueHandle_t queue, void *item, TickType_t wait)
{
    (void)queue, (void)item, (void)wait;
    abort();
}

BaseType_t xQueueReset(QueueHandle_t queue)
{
    (void)queue;
    return pdTRUE;
}

TaskHandle_t xTaskGetCurrentTaskHandle(void)
{
    return NULL;
}

void vTaskDelay(TickType_t ticks)
{
    host_ticks += ticks;
}

void vTaskDelete(TaskHandle_t task)
{
    (void)task;
    abort();
}

uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t wait)
{
    (void)clear, (void)wait;
    return 0;
}

void xTaskNotifyGive(TaskHandle_t task)
{
    (void)task;
}

BaseType_t xTaskCreatePinnedToCore(void (*task_function)(void *), const char *name, uint32_t stack_size, void *argument,
                                   UBaseType_t priority, TaskHandle_t *handle, BaseType_t core)
{
    (void)task_function, (void)name, (void)stack_size, (void)argument, (void)priority, (void)handle, (void)core;
    return pdTRUE;
}
