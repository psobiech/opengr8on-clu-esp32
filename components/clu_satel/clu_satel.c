/**
 * @file clu_satel.c
 * @brief GATE ALARM objects, C side: the connection task (ETHM-1 integration protocol) and the Lua
 *        bindings used by satel.lua.
 *
 * Threading: the Lua task only touches the configuration, the pending commands and the status
 * (under s_lock) and the message queue; the connection task never calls into Lua.
 *
 * Connection: polls 00 (inputs violated, 256) -> 0A (partitions armed, 32) -> 17 (outputs, 256)
 * every UpdateTime, one request at a time; queued commands go out whenever no reply is awaited.
 * Result 0 refreshes the state at once; any other result but FF becomes LastError. No reply in
 * 4 s, a dropped or corrupted connection: closed, reconnected after 2 s.
 */
#include "clu_satel.h"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "clu_lua.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "psa/crypto.h"
#include "satel_proto.h"

static const char *TAG = "satel";

extern const char satel_lua_start[] asm("_binary_satel_lua_start");
extern const char satel_lua_end[] asm("_binary_satel_lua_end");

#define TASK_STACK          (4 * 1024)
#define MESSAGE_QUEUE       16
#define PENDING_MAX         16
#define SLICE_MS            50   // socket wait per loop: commands from Lua go out within this
#define REPLY_TIMEOUT_MS    4000 // also the connect timeout
#define RECONNECT_DELAY_MS  2000
#define DEFAULT_PORT        7094
#define DEFAULT_UPDATE_MS   1000
#define BITMAP_PARTITIONS   4    // 32 partitions
#define BITMAP_LARGE        32   // 256 inputs / outputs
#define FRAME_CAPACITY      (2 * (SATEL_PAYLOAD_MAX + 2) + 4)

/** @brief Message kinds for the Lua task. */
typedef enum { MSG_ONLINE, MSG_OFFLINE, MSG_ERROR, MSG_INPUTS, MSG_ZONES, MSG_OUTPUTS } message_kind_t;

static const char *const MESSAGE_NAMES[] = {
    [MSG_ONLINE] = "online", [MSG_OFFLINE] = "offline", [MSG_ERROR] = "error",
    [MSG_INPUTS] = "inputs", [MSG_ZONES] = "zones",     [MSG_OUTPUTS] = "outputs",
};

/** @brief Message for the Lua task. */
typedef struct {
    uint32_t epoch; // s_epoch when posted: messages of a stopped connection are dropped
    uint8_t kind;   // message_kind_t
    uint8_t length; // bytes in data
    uint8_t data[BITMAP_LARGE];
} message_t;

/** @brief Connection settings (the Satel object's features). */
typedef struct {
    bool enabled; // a Satel object exists
    struct in_addr address;
    uint16_t port;
    uint8_t admin_code[SATEL_CODE_LENGTH];
    uint32_t update_ms;
    bool encrypted;
    char key[SATEL_KEY_LENGTH + 1];
} config_t;

/** @brief Command waiting to be sent. */
typedef struct {
    uint8_t command;
    uint16_t index; // bit: input / output / partition number - 1
    bool has_code;
    uint8_t code[SATEL_CODE_LENGTH];
} pending_t;

// Shared with the Lua task, under s_lock.
static SemaphoreHandle_t s_lock;
static QueueHandle_t s_messages;
static config_t s_config;
static uint32_t s_generation; // incremented on every configuration change / stop
static uint32_t s_epoch;      // incremented on stop
static bool s_reset_state;    // stop: forget the bitmaps
static pending_t s_pending[PENDING_MAX];
static int s_pending_count;
static bool s_online;
static int s_last_error;
static bool s_started;

/** @brief State of the connection task (task private). */
typedef struct {
    config_t config;
    uint32_t generation;
    uint32_t epoch;
    int socket_fd; // -1 = closed
    psa_key_id_t key_id;
    satel_session_t session;
    satel_decoder_t decoder;
    uint8_t pdu[SATEL_PDU_MAX];
    size_t pdu_expected; // encrypted: length of the PDU being received, 0 = waiting for its length byte
    size_t pdu_received;
    bool awaiting_reply;
    int64_t reply_deadline;
    bool poll_due;
    int64_t next_poll_at;
    int64_t reconnect_at;
    bool online;
    uint8_t inputs[BITMAP_LARGE];
    uint8_t zones[BITMAP_PARTITIONS];
    uint8_t outputs[BITMAP_LARGE];
} connection_t;

static int l_config(lua_State *L);
static int l_stop(lua_State *L);
static int l_command(lua_State *L);
static int l_status(lua_State *L);
static int l_poll(lua_State *L);
static void satel_task(void *arg);
static void apply_config(connection_t *connection, int64_t now);
static void open_connection(connection_t *connection, int64_t now);
static void close_connection(connection_t *connection, int64_t reconnect_delay_ms, const char *reason);
static void service_connection(connection_t *connection);
static void receive_bytes(connection_t *connection, const uint8_t *bytes, size_t length);
static void receive_encrypted(connection_t *connection, uint8_t byte);
static void handle_payload(connection_t *connection, const uint8_t *payload, size_t length);
static void send_next(connection_t *connection);
static void send_payload(connection_t *connection, const uint8_t *payload, size_t length);
static bool take_pending(pending_t *pending);
static size_t bitmap_size(uint8_t command);
static void update_bitmap(const connection_t *connection, uint8_t *stored, size_t size, const uint8_t *received,
                          size_t received_length, message_kind_t kind);
static void set_status(connection_t *connection, bool online, int last_error);
static void post(const connection_t *connection, message_kind_t kind, const uint8_t *data, size_t length);
static void aes_block(void *context, bool decrypt, const uint8_t input[16], uint8_t output[16]);
static int64_t now_ms(void);

static const luaL_Reg s_functions[] = {
    {"satel_config", l_config}, {"satel_stop", l_stop},  {"satel_command", l_command},
    {"satel_status", l_status}, {"satel_poll", l_poll}, {NULL, NULL},
};

void clu_satel_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_messages = xQueueCreate(MESSAGE_QUEUE, sizeof(message_t));
    clu_lua_register_ext(s_functions, satel_lua_start, satel_lua_end - satel_lua_start - 1, "=satel");
}

void clu_satel_start(void)
{
    if (s_started) {
        return;
    }
    s_started = true;
    xTaskCreate(satel_task, "satel", TASK_STACK, NULL, 4, NULL);
}

// ---------------------------------------------------------------------------
// Lua bindings (merged into __clu, used by satel.lua only)
// ---------------------------------------------------------------------------
// __clu.satel_config(ip, port, admin_code, update_ms, encrypted, key): connect with these settings
static int l_config(lua_State *L)
{
    const char *address_text = luaL_checkstring(L, 1);
    lua_Integer port = luaL_checkinteger(L, 2);
    const char *admin_text = luaL_checkstring(L, 3);
    lua_Integer update_ms = luaL_checkinteger(L, 4);
    bool encrypted = lua_toboolean(L, 5);
    const char *key = luaL_checkstring(L, 6);
    config_t config = {.enabled = true, .encrypted = encrypted};
    if (!inet_aton(address_text, &config.address)) {
        config.address.s_addr = 0;
    }
    config.port = (uint16_t)port;
    if (!satel_code_parse(admin_text, config.admin_code)) {
        return luaL_error(L, "Satel: invalid admin code");
    }
    config.update_ms = update_ms > 0 ? (uint32_t)update_ms : DEFAULT_UPDATE_MS;
    strncpy(config.key, key, SATEL_KEY_LENGTH);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_config = config;
    s_generation++;
    xSemaphoreGive(s_lock);
    return 0;
}

// __clu.satel_stop(): disconnect, drop the queued commands and messages, forget the state
static int l_stop(lua_State *L)
{
    (void)L;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_config.enabled = false;
    s_generation++;
    s_epoch++;
    s_reset_state = true;
    s_pending_count = 0;
    s_online = false;
    s_last_error = 0;
    xQueueReset(s_messages);
    xSemaphoreGive(s_lock);
    return 0;
}

// __clu.satel_command(command, index, code_text | nil) -> true if queued
static int l_command(lua_State *L)
{
    pending_t pending = {.command = (uint8_t)luaL_checkinteger(L, 1)};
    lua_Integer index = luaL_checkinteger(L, 2);
    const char *code_text = luaL_optstring(L, 3, NULL);
    size_t size = bitmap_size(pending.command);
    if (!size || index < 0 || index >= (lua_Integer)(size * 8)) {
        lua_pushboolean(L, false);
        return 1;
    }
    pending.index = (uint16_t)index;
    static const uint8_t NO_CODE[SATEL_CODE_LENGTH] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    pending.has_code = code_text && satel_code_parse(code_text, pending.code) &&
                       memcmp(pending.code, NO_CODE, sizeof NO_CODE) != 0; // else the admin code
    size_t group = bitmap_size(pending.command);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int slot = 0;
    while (slot < s_pending_count && // the last command per object (group + index) wins
           !(bitmap_size(s_pending[slot].command) == group && s_pending[slot].index == pending.index)) {
        slot++;
    }
    if (slot == PENDING_MAX) { // full: drop the oldest
        memmove(s_pending, s_pending + 1, (PENDING_MAX - 1) * sizeof s_pending[0]);
        slot = PENDING_MAX - 1;
        ESP_LOGW(TAG, "command queue full, oldest dropped");
    }
    s_pending[slot] = pending;
    if (slot == s_pending_count) {
        s_pending_count++;
    }
    xSemaphoreGive(s_lock);
    lua_pushboolean(L, true);
    return 1;
}

// __clu.satel_status() -> online, last_error
static int l_status(lua_State *L)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool online = s_online;
    int last_error = s_last_error;
    xSemaphoreGive(s_lock);
    lua_pushboolean(L, online);
    lua_pushinteger(L, last_error);
    return 2;
}

// __clu.satel_poll() -> "online" | "offline" | "error", code | "inputs" / "zones" / "outputs", bitmap | nil
static int l_poll(lua_State *L)
{
    message_t message;
    bool current = false;
    while (!current) {
        if (!s_messages || xQueueReceive(s_messages, &message, 0) != pdTRUE) {
            return 0;
        }
        xSemaphoreTake(s_lock, portMAX_DELAY);
        current = message.epoch == s_epoch;
        xSemaphoreGive(s_lock);
    }
    lua_pushstring(L, MESSAGE_NAMES[message.kind]);
    if (message.kind == MSG_ERROR) {
        lua_pushinteger(L, message.data[0]);
        return 2;
    }
    if (message.kind >= MSG_INPUTS) {
        lua_pushlstring(L, (const char *)message.data, message.length);
        return 2;
    }
    return 1;
}

// ---------------------------------------------------------------------------
// Connection task
// ---------------------------------------------------------------------------
static void satel_task(void *arg)
{
    (void)arg;
    static connection_t connection = {.socket_fd = -1, .generation = UINT32_MAX}; // off the task stack
    for (;;) {
        int64_t now = now_ms();
        apply_config(&connection, now);
        if (connection.socket_fd >= 0) {
            service_connection(&connection);
            continue;
        }
        const config_t *config = &connection.config;
        if (config->enabled && config->address.s_addr && config->port && now >= connection.reconnect_at) {
            open_connection(&connection, now);
        } else {
            vTaskDelay(pdMS_TO_TICKS(SLICE_MS));
        }
    }
}

/**
 * @brief Take a changed configuration; a changed address / port / encryption reconnects at once.
 *
 * After a stop (script reload) the connection is closed under the old epoch, so the new scripts
 * see neither its disconnect nor its old state, and start from a fresh connection.
 */
static void apply_config(connection_t *connection, int64_t now)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool changed = s_generation != connection->generation;
    config_t config = s_config;
    bool stopped = s_reset_state;
    s_reset_state = false;
    uint32_t epoch = s_epoch;
    connection->generation = s_generation;
    xSemaphoreGive(s_lock);
    const config_t *previous = &connection->config;
    bool reconnect = stopped || config.enabled != previous->enabled ||
                     config.address.s_addr != previous->address.s_addr || config.port != previous->port ||
                     config.encrypted != previous->encrypted || strcmp(config.key, previous->key) != 0;
    if (changed && reconnect && connection->socket_fd >= 0) {
        close_connection(connection, 0, stopped ? "stopped" : "settings changed");
    }
    connection->epoch = epoch;
    if (stopped) {
        connection->online = false;
        memset(connection->inputs, 0, sizeof connection->inputs);
        memset(connection->zones, 0, sizeof connection->zones);
        memset(connection->outputs, 0, sizeof connection->outputs);
    }
    if (!changed) {
        return;
    }
    if (config.update_ms != previous->update_ms) {
        connection->next_poll_at = now + config.update_ms;
    }
    connection->config = config;
    if (reconnect) {
        connection->reconnect_at = now;
    }
}

static void open_connection(connection_t *connection, int64_t now)
{
    const config_t *config = &connection->config;
    connection->reconnect_at = now + RECONNECT_DELAY_MS; // if this attempt fails
    int socket_fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (socket_fd < 0) {
        ESP_LOGW(TAG, "cannot create TCP socket");
        return;
    }
    fcntl(socket_fd, F_SETFL, O_NONBLOCK);
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_port = htons(config->port), .sin_addr = config->address};
    char address_text[16];
    inet_ntoa_r(config->address, address_text, sizeof address_text);
    ESP_LOGI(TAG, "connecting to %s:%u%s", address_text, config->port, config->encrypted ? " (encrypted)" : "");
    int result = connect(socket_fd, (struct sockaddr *)&address, sizeof address);
    if (result < 0 && errno == EINPROGRESS) {
        fd_set writable;
        FD_ZERO(&writable);
        FD_SET(socket_fd, &writable);
        struct timeval timeout = {.tv_sec = REPLY_TIMEOUT_MS / 1000};
        int socket_error = ETIMEDOUT;
        socklen_t error_length = sizeof socket_error;
        if (select(socket_fd + 1, NULL, &writable, NULL, &timeout) == 1) {
            getsockopt(socket_fd, SOL_SOCKET, SO_ERROR, &socket_error, &error_length);
        }
        result = socket_error ? -1 : 0;
        errno = socket_error;
    }
    if (result < 0) {
        ESP_LOGW(TAG, "connect failed: %d", errno);
        close(socket_fd);
        return;
    }
    connection->key_id = 0;
    if (config->encrypted) {
        uint8_t key[24];
        satel_key_derive(config->key, key);
        psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
        psa_set_key_type(&attributes, PSA_KEY_TYPE_AES);
        psa_set_key_bits(&attributes, 192);
        psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_ENCRYPT | PSA_KEY_USAGE_DECRYPT);
        psa_set_key_algorithm(&attributes, PSA_ALG_ECB_NO_PADDING);
        if (psa_import_key(&attributes, key, sizeof key, &connection->key_id) != PSA_SUCCESS) {
            ESP_LOGE(TAG, "cannot import the integration key");
            close(socket_fd);
            return;
        }
    }
    ESP_LOGI(TAG, "connected");
    connection->socket_fd = socket_fd;
    connection->session = (satel_session_t){0};
    connection->decoder = (satel_decoder_t){0};
    connection->pdu_expected = 0;
    connection->awaiting_reply = false;
    connection->poll_due = true;
    connection->next_poll_at = now + config->update_ms;
    send_next(connection);
}

/** @brief Close the socket; OnDisconnected if the panel had answered. */
static void close_connection(connection_t *connection, int64_t reconnect_delay_ms, const char *reason)
{
    ESP_LOGW(TAG, "connection closed: %s", reason);
    close(connection->socket_fd);
    connection->socket_fd = -1;
    if (connection->key_id) {
        psa_destroy_key(connection->key_id);
        connection->key_id = 0;
    }
    connection->awaiting_reply = false;
    connection->reconnect_at = now_ms() + reconnect_delay_ms;
    if (connection->online) {
        set_status(connection, false, 0);
        post(connection, MSG_OFFLINE, NULL, 0);
    }
}

/** @brief Wait up to one slice for data, then run the reply timeout and the poll timer. */
static void service_connection(connection_t *connection)
{
    fd_set readable;
    FD_ZERO(&readable);
    FD_SET(connection->socket_fd, &readable);
    struct timeval timeout = {.tv_usec = SLICE_MS * 1000};
    if (select(connection->socket_fd + 1, &readable, NULL, NULL, &timeout) == 1) {
        uint8_t received[128];
        int received_length = recv(connection->socket_fd, received, sizeof received, 0);
        if (received_length == 0) {
            close_connection(connection, RECONNECT_DELAY_MS, "EOF");
            return;
        }
        if (received_length < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
            close_connection(connection, RECONNECT_DELAY_MS, "receive error");
            return;
        }
        if (received_length > 0) {
            receive_bytes(connection, received, (size_t)received_length);
        }
    }
    if (connection->socket_fd < 0) {
        return;
    }
    int64_t now = now_ms();
    if (connection->awaiting_reply && now >= connection->reply_deadline) {
        close_connection(connection, RECONNECT_DELAY_MS, "reply timeout");
        return;
    }
    if (now >= connection->next_poll_at) {
        connection->poll_due = true;
        connection->next_poll_at = now + connection->config.update_ms;
    }
    if (!connection->awaiting_reply) {
        send_next(connection);
    }
}

static void receive_bytes(connection_t *connection, const uint8_t *bytes, size_t length)
{
    for (size_t i = 0; i < length && connection->socket_fd >= 0; i++) {
        if (connection->config.encrypted) {
            receive_encrypted(connection, bytes[i]);
            continue;
        }
        int payload_length = satel_decoder_push(&connection->decoder, bytes[i]);
        if (payload_length > 0) {
            handle_payload(connection, connection->decoder.payload, (size_t)payload_length);
        } else if (payload_length < 0) {
            ESP_LOGW(TAG, "invalid frame dropped");
        }
    }
}

/** @brief Encrypted stream: length byte, PDU; the frame inside must be complete. */
static void receive_encrypted(connection_t *connection, uint8_t byte)
{
    if (!connection->pdu_expected) {
        if (!byte) {
            close_connection(connection, RECONNECT_DELAY_MS, "null encrypted frame length");
            return;
        }
        connection->pdu_expected = byte;
        connection->pdu_received = 0;
        return;
    }
    connection->pdu[connection->pdu_received++] = byte;
    if (connection->pdu_received < connection->pdu_expected) {
        return;
    }
    size_t pdu_length = connection->pdu_expected;
    connection->pdu_expected = 0;
    int frame_offset = satel_pdu_unwrap(&connection->session, connection->pdu, pdu_length, aes_block,
                                        &connection->key_id);
    if (frame_offset < 0) {
        close_connection(connection, RECONNECT_DELAY_MS, "id_s mismatch");
        return;
    }
    satel_decoder_t decoder = {0};
    for (size_t i = (size_t)frame_offset; i < pdu_length; i++) {
        int payload_length = satel_decoder_push(&decoder, connection->pdu[i]);
        if (payload_length > 0) {
            handle_payload(connection, decoder.payload, (size_t)payload_length);
            return;
        }
    }
    close_connection(connection, RECONNECT_DELAY_MS, "invalid frame received");
}

/** @brief A reply from the panel: store the state, chain the next request. */
static void handle_payload(connection_t *connection, const uint8_t *payload, size_t length)
{
    static const uint8_t PARTITIONS_REQUEST[] = {SATEL_CMD_PARTITIONS_REALLY_ARMED};
    static const uint8_t OUTPUTS_REQUEST[] = {SATEL_CMD_OUTPUTS_STATE, 0x00};
    connection->awaiting_reply = false;
    bool was_online = connection->online;
    set_status(connection, true, 0); // before the message: OnConnected already reads State 1
    if (!was_online) {
        post(connection, MSG_ONLINE, NULL, 0);
    }
    const uint8_t *data = payload + 1;
    size_t data_length = length - 1;
    switch (payload[0]) {
    case SATEL_CMD_ZONES_VIOLATION:
        send_payload(connection, PARTITIONS_REQUEST, sizeof PARTITIONS_REQUEST);
        update_bitmap(connection, connection->inputs, sizeof connection->inputs, data, data_length, MSG_INPUTS);
        return;
    case SATEL_CMD_PARTITIONS_REALLY_ARMED:
        send_payload(connection, OUTPUTS_REQUEST, sizeof OUTPUTS_REQUEST);
        update_bitmap(connection, connection->zones, sizeof connection->zones, data, data_length, MSG_ZONES);
        return;
    case SATEL_CMD_OUTPUTS_STATE:
        update_bitmap(connection, connection->outputs, sizeof connection->outputs, data, data_length, MSG_OUTPUTS);
        break;
    case SATEL_CMD_RESULT: {
        int result = data_length ? data[0] : 0;
        if (result == 0) { // done: show its effect at once
            connection->poll_due = true;
        } else if (result != 0xFF) { // 0xFF: accepted, being processed
            ESP_LOGW(TAG, "result %02x", result);
            set_status(connection, true, result);
            uint8_t code = (uint8_t)result;
            post(connection, MSG_ERROR, &code, 1);
        }
        break;
    }
    default:
        ESP_LOGW(TAG, "unknown response: %02x", payload[0]);
        break;
    }
    if (connection->socket_fd >= 0) {
        send_next(connection);
    }
}

/** @brief Idle link: a queued command first, else the poll when due. */
static void send_next(connection_t *connection)
{
    pending_t pending;
    if (take_pending(&pending)) {
        uint8_t payload[1 + SATEL_CODE_LENGTH + BITMAP_LARGE] = {pending.command};
        memcpy(payload + 1, pending.has_code ? pending.code : connection->config.admin_code, SATEL_CODE_LENGTH);
        size_t size = bitmap_size(pending.command);
        payload[1 + SATEL_CODE_LENGTH + pending.index / 8] = (uint8_t)(1u << (pending.index % 8));
        send_payload(connection, payload, 1 + SATEL_CODE_LENGTH + size);
        return;
    }
    if (connection->poll_due) {
        static const uint8_t INPUTS_REQUEST[] = {SATEL_CMD_ZONES_VIOLATION, 0x00};
        connection->poll_due = false;
        send_payload(connection, INPUTS_REQUEST, sizeof INPUTS_REQUEST);
    }
}

static void send_payload(connection_t *connection, const uint8_t *payload, size_t length)
{
    uint8_t frame[FRAME_CAPACITY];
    size_t frame_length = satel_frame_encode(payload, length, frame, sizeof frame);
    uint8_t wrapped[SATEL_PDU_MAX + 1];
    const uint8_t *out = frame;
    size_t out_length = frame_length;
    if (connection->config.encrypted) {
        uint32_t random_value = esp_random();
        const uint8_t random_bytes[3] = {(uint8_t)(random_value >> 16), (uint8_t)(random_value >> 8),
                                         (uint8_t)random_value};
        out_length = satel_pdu_wrap(&connection->session, random_bytes, frame, frame_length, aes_block,
                                    &connection->key_id, wrapped, sizeof wrapped);
        out = wrapped;
    }
    if (!frame_length || !out_length || send(connection->socket_fd, out, out_length, 0) != (int)out_length) {
        close_connection(connection, RECONNECT_DELAY_MS, "send failed");
        return;
    }
    connection->awaiting_reply = true;
    connection->reply_deadline = now_ms() + REPLY_TIMEOUT_MS;
}

static bool take_pending(pending_t *pending)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool found = s_pending_count > 0;
    if (found) {
        *pending = s_pending[0];
        memmove(s_pending, s_pending + 1, (size_t)(--s_pending_count) * sizeof s_pending[0]);
    }
    xSemaphoreGive(s_lock);
    return found;
}

/** @brief Bitmap bytes of a command (partitions 4, outputs 32), 0 if not a supported command. */
static size_t bitmap_size(uint8_t command)
{
    switch (command) {
    case SATEL_CMD_FORCE_ARM:
    case SATEL_CMD_DISARM: return BITMAP_PARTITIONS;
    case SATEL_CMD_OUTPUTS_ON:
    case SATEL_CMD_OUTPUTS_OFF: return BITMAP_LARGE;
    default: return 0;
    }
}

/** @brief Store a received bitmap (a shorter one, e.g. 128 inputs, is zero filled); post it if changed. */
static void update_bitmap(const connection_t *connection, uint8_t *stored, size_t size, const uint8_t *received,
                          size_t received_length, message_kind_t kind)
{
    uint8_t bitmap[BITMAP_LARGE] = {0};
    memcpy(bitmap, received, received_length < size ? received_length : size);
    if (memcmp(stored, bitmap, size) != 0) {
        memcpy(stored, bitmap, size);
        post(connection, kind, bitmap, size);
    }
}

static void set_status(connection_t *connection, bool online, int last_error)
{
    connection->online = online;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_online = online;
    s_last_error = last_error;
    xSemaphoreGive(s_lock);
}

static void post(const connection_t *connection, message_kind_t kind, const uint8_t *data, size_t length)
{
    message_t message = {.epoch = connection->epoch, .kind = (uint8_t)kind, .length = (uint8_t)length};
    if (length) {
        memcpy(message.data, data, length);
    }
    if (xQueueSend(s_messages, &message, 0) != pdTRUE) {
        ESP_LOGW(TAG, "queue to Lua full: %s dropped", MESSAGE_NAMES[kind]);
    }
}

/** @brief satel_block_fn on the connection's PSA key (AES-192, ECB). */
static void aes_block(void *context, bool decrypt, const uint8_t input[16], uint8_t output[16])
{
    psa_key_id_t key_id = *(const psa_key_id_t *)context;
    uint8_t block_input[16];
    memcpy(block_input, input, sizeof block_input); // input and output may be the same buffer
    size_t output_length = 0;
    psa_status_t status = decrypt ? psa_cipher_decrypt(key_id, PSA_ALG_ECB_NO_PADDING, block_input, 16, output, 16,
                                                       &output_length)
                                  : psa_cipher_encrypt(key_id, PSA_ALG_ECB_NO_PADDING, block_input, 16, output, 16,
                                                       &output_length);
    if (status != PSA_SUCCESS) {
        memset(output, 0, 16);
    }
}

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}
