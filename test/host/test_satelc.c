// Host tests for the GATE ALARM objects, C side (clu_satel.c, included: state is static): the Lua
// bindings in a real VM and the connection task against a fake ETHM-1 behind fake sockets. The
// task runs for a number of 50 ms slices of a fake clock (every socket wait or delay is one slice),
// then leaves through a longjmp; its connection state is static, so the next run goes on from there.
// The fake panel answers every request at once (polls from its bitmaps, commands with a result),
// plain or as an encrypted PDU under a fake block cipher (stubs_psa). satel_proto.c is linked.
#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lualib.h"

static int host_fcntl(int fd, int command, ...);
#define fcntl host_fcntl

#include "../../components/clu_satel/clu_satel.c"

// The firmware embeds satel.lua via EMBED_TXTFILES (NUL-terminated); test_satel.lua tests it.
__asm__(".pushsection .rodata\n"
        ".global _binary_satel_lua_start\n_binary_satel_lua_start:\n.asciz \"return 1\"\n"
        ".global _binary_satel_lua_end\n_binary_satel_lua_end:\n"
        ".popsection\n");

static int failures;

static void check(const char *name, int cond)
{
    printf("%s %s\n", cond ? "ok  " : "FAIL", name);
    failures += !cond;
}

// ---------------------------------------------------------------- fakes: state
#define FAKE_QUEUE_CAPACITY 16
#define FAKE_ITEM_MAX       64
#define PANEL_SOCKET        9
#define PANEL_PORT          7094
#define PANEL_ADDRESS       "192.168.1.50"
#define FAKE_KEYS           4

struct host_queue {
    uint8_t items[FAKE_QUEUE_CAPACITY][FAKE_ITEM_MAX];
    UBaseType_t capacity, item_size;
    int count, head;
};
static struct host_queue s_message_queue;

static jmp_buf s_task_exit;
static int s_slices_left; // socket waits / delays until the task run ends
static int64_t s_now_ms;
static int s_tasks_created;
static const char *s_task_name;
static uint32_t s_task_stack;

static const luaL_Reg *s_registered_functions;
static size_t s_registered_source_length;
static const char *s_registered_chunk_name;
static lua_State *s_lua;

// Sockets: one TCP connection to the panel at a time.
static bool s_socket_open;
static int s_sockets_created, s_closes, s_connects;
static int s_connect_errno;      // connect(): 0 = connected at once, EINPROGRESS, or the failure
static int s_pending_socket_error; // SO_ERROR after EINPROGRESS: 0 = connected
static struct sockaddr_in s_connect_address;
static uint8_t s_inbox[1024];
static size_t s_inbox_length;
static bool s_peer_closed;

// The fake ETHM-1.
static bool s_panel_answers = true;
static bool s_panel_wrong_id; // encrypted reply carrying an id_r that is not the CLU's last id_s
static const char *s_panel_key; // integration key of the panel; NULL: plain
static satel_session_t s_panel_session;
static uint8_t s_panel_inputs[BITMAP_LARGE];
static size_t s_panel_inputs_length = BITMAP_LARGE; // 16: an INTEGRA with 128 inputs
static uint8_t s_panel_zones[BITMAP_PARTITIONS];
static uint8_t s_panel_outputs[BITMAP_LARGE];
static uint8_t s_panel_result; // reply to a command
static uint8_t s_requests[64]; // command byte of every request received since the last clear
static int s_request_count;
static uint8_t s_last_command[1 + SATEL_CODE_LENGTH + BITMAP_LARGE]; // last request that was not a poll
static size_t s_last_command_length;
static size_t s_last_send_length;
static uint8_t s_last_send_first_byte;

// PSA: imported keys.
static uint8_t s_keys[FAKE_KEYS][24];
static bool s_key_used[FAKE_KEYS];
static int s_keys_live;

static char s_message_kind[16]; // last satel_poll(): kind ("" = nothing), first byte / error code
static int s_message_value;

static void test_bindings_before_start(void);
static void test_plain_connection(void);
static void test_commands(void);
static void test_connection_loss(void);
static void test_stop_and_settings(void);
static void test_connect_failures(void);
static void test_encrypted_connection(void);
static void run_task(int64_t duration_ms);
static void configure(const char *admin_code, int update_ms, bool encrypted, const char *key);
static bool poll_message(const char *expected_kind, int expected_value);
static bool no_message(void);
static bool status_is(bool online, int last_error);
static void clear_requests(void);
static bool requested(uint8_t command);
static void lua_run(const char *code);
static void panel_receive(const uint8_t *bytes, size_t length);
static void panel_answer(const uint8_t *payload, size_t length);
static void panel_block(void *context, bool decrypt, const uint8_t input[16], uint8_t output[16]);
static void fake_cipher(const uint8_t key[24], bool decrypt, const uint8_t input[16], uint8_t output[16]);

int main(void)
{
    s_lua = luaL_newstate();
    luaL_openlibs(s_lua);
    for (const luaL_Reg *function = s_functions; function->name; function++) {
        lua_register(s_lua, function->name, function->func);
    }
    test_bindings_before_start();
    test_plain_connection();
    test_commands();
    test_connection_loss();
    test_stop_and_settings();
    test_connect_failures();
    test_encrypted_connection();
    check("mutex given back after every take", host_mutex_held == 0);
    lua_close(s_lua);
    return failures ? 1 : 0;
}

// ---------------------------------------------------------------- init, start, bindings
static void test_bindings_before_start(void)
{
    lua_run("kind = satel_poll()");
    check("poll before init: nothing", no_message());

    clu_satel_init();
    check("bindings registered with satel.lua", s_registered_functions == s_functions &&
                                                    strcmp(s_registered_chunk_name, "=satel") == 0 &&
                                                    s_registered_source_length == strlen("return 1"));
    check("poll with nothing queued: nothing", no_message());
    check("status before any connection: offline, no error", status_is(false, 0));

    clu_satel_start();
    check("start: connection task", s_tasks_created == 1 && strcmp(s_task_name, "satel") == 0 &&
                                        s_task_stack == 4 * 1024);
    clu_satel_start();
    check("second start does nothing", s_tasks_created == 1);

    run_task(500);
    check("no Satel object: no connection", s_connects == 0 && s_sockets_created == 0);

    lua_run("ok, err = pcall(satel_config, '" PANEL_ADDRESS "', 7094, '12x4', 1000, false, '')");
    lua_getglobal(s_lua, "err");
    const char *error = lua_tostring(s_lua, -1);
    check("invalid admin code: Lua error", error && strstr(error, "Satel: invalid admin code"));
    lua_pop(s_lua, 1);

    lua_run("ok = satel_command(0x84, 0, nil)");
    lua_getglobal(s_lua, "ok");
    check("command queued while not connected", lua_toboolean(s_lua, -1));
    lua_pop(s_lua, 1);
    lua_run("satel_stop()");
}

// ---------------------------------------------------------------- polling
static void test_plain_connection(void)
{
    s_panel_inputs[0] = 0x01; // input 1 violated
    s_panel_zones[0] = 0x02;  // partition 2 armed
    configure("1234", 1000, false, "");
    run_task(400);
    char expected_address[16];
    inet_ntop(AF_INET, &s_connect_address.sin_addr, expected_address, sizeof expected_address);
    check("connects to the configured address and port", s_connects == 1 && s_socket_open &&
                                                              strcmp(expected_address, PANEL_ADDRESS) == 0 &&
                                                              ntohs(s_connect_address.sin_port) == PANEL_PORT);
    check("first poll: inputs, then partitions, then outputs",
          s_request_count == 3 && s_requests[0] == SATEL_CMD_ZONES_VIOLATION &&
              s_requests[1] == SATEL_CMD_PARTITIONS_REALLY_ARMED && s_requests[2] == SATEL_CMD_OUTPUTS_STATE);
    check("first answer: online", poll_message("online", -1));
    check("inputs changed: bitmap with input 1", poll_message("inputs", 0x01));
    check("partitions changed: bitmap with partition 2", poll_message("zones", 0x02));
    check("outputs all off as before: no message", no_message());
    check("status online, no error", status_is(true, 0));

    clear_requests();
    run_task(500);
    check("no poll before UpdateTime", s_request_count == 0);
    run_task(600);
    check("poll again after UpdateTime", s_request_count == 3);
    check("nothing changed: no message", no_message());

    s_panel_inputs_length = 16; // 128 inputs: the rest zero filled
    s_panel_inputs[0] = 0x00;
    s_panel_inputs[15] = 0x80;
    s_panel_outputs[31] = 0x80; // output 256 on
    run_task(1100);
    lua_run("kind, data = satel_poll(); size, last = #data, data:byte(16)");
    lua_getglobal(s_lua, "size");
    lua_getglobal(s_lua, "last");
    check("shorter inputs bitmap: zero filled to 32 bytes", lua_tointeger(s_lua, -2) == BITMAP_LARGE &&
                                                               lua_tointeger(s_lua, -1) == 0x80);
    lua_pop(s_lua, 2);
    lua_run("kind, data = satel_poll(); last = data:byte(32)");
    lua_getglobal(s_lua, "kind");
    lua_getglobal(s_lua, "last");
    check("output 256 on: outputs bitmap", strcmp(lua_tostring(s_lua, -2), "outputs") == 0 &&
                                              lua_tointeger(s_lua, -1) == 0x80);
    lua_pop(s_lua, 2);
    check("no more messages", no_message());
    s_panel_inputs_length = BITMAP_LARGE;

    static const uint8_t BAD_CHECKSUM[] = {0xFE, 0xFE, 0x00, 0x01, 0x02, 0xFE, 0x0D};
    memcpy(s_inbox, BAD_CHECKSUM, sizeof BAD_CHECKSUM);
    s_inbox_length = sizeof BAD_CHECKSUM;
    int closes = s_closes;
    run_task(100);
    check("corrupted frame dropped, connection kept", s_closes == closes && s_socket_open && no_message());
}

// ---------------------------------------------------------------- commands
static void test_commands(void)
{
    clear_requests();
    lua_run("ok = satel_command(0xA0, 1, nil)");
    run_task(300); // a command waits for a running poll cycle; its result 0 starts the next
    static const uint8_t ARM_WITH_ADMIN_CODE[] = {SATEL_CMD_FORCE_ARM, 0x12, 0x34, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                                                  0xFF, 0x02, 0x00, 0x00, 0x00};
    check("force arm partition 2 with the admin code", requested(SATEL_CMD_FORCE_ARM) &&
                                                           s_last_command_length == sizeof ARM_WITH_ADMIN_CODE &&
                                                           memcmp(s_last_command, ARM_WITH_ADMIN_CODE,
                                                                  sizeof ARM_WITH_ADMIN_CODE) == 0);
    check("result 0: state polled at once", requested(SATEL_CMD_ZONES_VIOLATION));

    clear_requests();
    lua_run("satel_command(0x84, 31, '5678')");
    run_task(300);
    static const uint8_t DISARM_WITH_USER_CODE[] = {SATEL_CMD_DISARM, 0x56, 0x78, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                                                    0xFF, 0x00, 0x00, 0x00, 0x80};
    check("disarm partition 32 with the object's code",
          s_last_command_length == sizeof DISARM_WITH_USER_CODE &&
              memcmp(s_last_command, DISARM_WITH_USER_CODE, sizeof DISARM_WITH_USER_CODE) == 0);

    clear_requests();
    lua_run("satel_command(0x88, 10, 'FFFFFFFFFFFFFFFF')");
    run_task(300);
    check("output on, code all F: the admin code, bit 11 of 256",
          s_last_command[0] == SATEL_CMD_OUTPUTS_ON && s_last_command[1] == 0x12 &&
              s_last_command_length == 1 + SATEL_CODE_LENGTH + BITMAP_LARGE && s_last_command[10] == 0x04);

    clear_requests();
    lua_run("satel_command(0x88, 3, nil); satel_command(0x89, 3, nil); satel_command(0x88, 4, nil)");
    run_task(500);
    uint8_t output_commands[4];
    int output_command_count = 0;
    for (int i = 0; i < s_request_count && output_command_count < 4; i++) {
        if (s_requests[i] == SATEL_CMD_OUTPUTS_ON || s_requests[i] == SATEL_CMD_OUTPUTS_OFF) {
            output_commands[output_command_count++] = s_requests[i];
        }
    }
    check("the last command per object wins, in queue order",
          output_command_count == 2 && output_commands[0] == SATEL_CMD_OUTPUTS_OFF &&
              output_commands[1] == SATEL_CMD_OUTPUTS_ON && s_last_command[9] == 0x10);

    lua_run("unknown = satel_command(0x11, 0, nil); too_far = satel_command(0xA0, 32, nil);"
            "negative = satel_command(0x89, -1, nil); last_output = satel_command(0x89, 255, nil)");
    lua_getglobal(s_lua, "unknown");
    lua_getglobal(s_lua, "too_far");
    lua_getglobal(s_lua, "negative");
    lua_getglobal(s_lua, "last_output");
    check("unknown command, index out of range: refused; output 256 accepted",
          !lua_toboolean(s_lua, -4) && !lua_toboolean(s_lua, -3) && !lua_toboolean(s_lua, -2) &&
              lua_toboolean(s_lua, -1));
    lua_pop(s_lua, 4);
    run_task(300);

    s_panel_result = 0xFF;
    clear_requests();
    lua_run("satel_command(0xA0, 0, nil)");
    run_task(300);
    check("result FF (accepted): sent, no error", requested(SATEL_CMD_FORCE_ARM) && no_message() &&
                                                       status_is(true, 0));

    s_panel_result = 0x01;
    lua_run("satel_command(0xA0, 0, '0000')");
    run_task(300);
    check("result 01 (wrong code): error message", poll_message("error", 0x01));
    check("LastError 1, still online", status_is(true, 1));
    s_panel_result = 0x00;
    run_task(1000);
    check("next answer clears LastError", status_is(true, 0));

    for (int i = 0; i < PENDING_MAX + 2; i++) {
        char code[48];
        snprintf(code, sizeof code, "satel_command(0x88, %d, nil)", i);
        lua_run(code);
    }
    check("queue full: oldest dropped", s_pending_count == PENDING_MAX && s_pending[0].index == 2 &&
                                            s_pending[PENDING_MAX - 1].index == PENDING_MAX + 1);
    run_task(2000);
    check("queued commands all sent", s_pending_count == 0);
    check("no messages from the commands", no_message());
}

// ---------------------------------------------------------------- lost connection
static void test_connection_loss(void)
{
    run_task(1000); // a full cycle done: nothing awaited
    s_panel_answers = false;
    int connects = s_connects;
    run_task(5500); // next poll within 1 s, its reply missing for 4 s
    check("no reply in 4 s: closed, offline", !s_socket_open && poll_message("offline", -1) &&
                                                  status_is(false, 0) && s_connects == connects);
    run_task(2000);
    check("reconnected after 2 s", s_connects == connects + 1 && s_socket_open);
    check("no answer yet: not online again", no_message());

    s_panel_answers = true;
    run_task(7000); // the unanswered poll times out, then the next connection works
    check("online again with the panel answering", poll_message("online", -1) && status_is(true, 0));
    check("state unchanged across the reconnect: no bitmaps", no_message());

    connects = s_connects;
    s_peer_closed = true;
    run_task(300); // buffered data first, then EOF
    check("closed by the panel: offline", !s_socket_open && poll_message("offline", -1));
    run_task(1000);
    check("no reconnect before 2 s", s_connects == connects);
    run_task(1500);
    check("reconnect after 2 s, online", s_connects == connects + 1 && poll_message("online", -1));
}

// ---------------------------------------------------------------- stop, settings
static void test_stop_and_settings(void)
{
    lua_run("satel_command(0x88, 0, nil)");
    int closes = s_closes, connects = s_connects;
    lua_run("satel_stop()");
    check("stop: offline, queue and commands dropped at once", status_is(false, 0) && s_pending_count == 0 &&
                                                                   no_message());
    run_task(3000);
    check("stop: connection closed, no reconnect", s_closes == closes + 1 && !s_socket_open &&
                                                       s_connects == connects);
    check("stop: the old connection's offline not seen", no_message());

    configure("1234", 1000, false, "");
    run_task(300);
    check("new script: fresh connection, state sent again", s_connects == connects + 1 &&
                                                                poll_message("online", -1) &&
                                                                poll_message("inputs", 0x00) &&
                                                                poll_message("zones", 0x02) &&
                                                                poll_message("outputs", 0x00));

    closes = s_closes;
    connects = s_connects;
    configure("1234", 300, false, "");
    clear_requests();
    run_task(700);
    check("UpdateTime changed: same connection, polls every 300 ms",
          s_closes == closes && s_connects == connects && s_request_count >= 6);

    configure("4321", 300, false, "");
    lua_run("satel_command(0x89, 0, nil)");
    run_task(300);
    check("admin code changed: same connection, new code used", s_closes == closes &&
                                                                    s_last_command[1] == 0x43);

    lua_run("satel_config('" PANEL_ADDRESS "', 7095, '4321', 300, false, '')");
    run_task(100);
    check("port changed: reconnected at once", s_closes == closes + 1 && s_connects == connects + 1 &&
                                                   ntohs(s_connect_address.sin_port) == 7095);
    check("reconnect for settings: offline, then online", poll_message("offline", -1) &&
                                                              poll_message("online", -1));

    lua_run("satel_config('not an address', 7095, '4321', 300, false, '')");
    run_task(3000);
    check("invalid address: no connection", !s_socket_open && s_connects == connects + 1 &&
                                                poll_message("offline", -1));
    lua_run("satel_stop()");
    run_task(100);
}

// ---------------------------------------------------------------- connect
static void test_connect_failures(void)
{
    int connects = s_connects, closes = s_closes;
    s_connect_errno = ECONNREFUSED;
    configure("1234", 1000, false, "");
    run_task(100);
    check("connect refused: socket closed", s_connects == connects + 1 && s_closes == closes + 1 && !s_socket_open);
    run_task(1000);
    check("no retry before 2 s", s_connects == connects + 1);
    run_task(1100);
    check("retry after 2 s", s_connects == connects + 2);

    s_connect_errno = EINPROGRESS;
    s_pending_socket_error = ETIMEDOUT;
    run_task(2100);
    check("connect in progress, then failed: socket closed", s_connects == connects + 3 && !s_socket_open &&
                                                                 no_message());

    s_pending_socket_error = 0;
    run_task(2100);
    check("connect in progress, then connected: online", s_socket_open && poll_message("online", -1));
    s_connect_errno = 0;
    lua_run("satel_stop()");
    run_task(100);
}

// ---------------------------------------------------------------- ETHM-1 Plus
static void test_encrypted_connection(void)
{
    s_panel_key = "abcdefgh";
    clear_requests();
    configure("1234", 1000, true, "abcdefgh");
    run_task(300);
    check("encrypted poll: one-block PDU after its length byte", s_last_send_first_byte == 16 &&
                                                                     s_last_send_length == 17);
    check("encrypted: the panel reads the polls", s_request_count == 3 && s_requests[0] == SATEL_CMD_ZONES_VIOLATION);
    check("encrypted: online with the panel's state", poll_message("online", -1) && poll_message("inputs", 0x00) &&
                                                          poll_message("zones", 0x02) && poll_message("outputs", 0x00));
    check("encrypted: one key imported", s_keys_live == 1);

    clear_requests();
    lua_run("satel_command(0x84, 0, nil)");
    run_task(1200);
    check("encrypted: command and following polls answered", requested(SATEL_CMD_DISARM) && s_socket_open &&
                                                                 status_is(true, 0));

    int connects = s_connects;
    s_panel_key = "ABCDEFGH";
    configure("1234", 1000, true, "ABCDEFGH");
    run_task(100);
    check("key changed: reconnected, old key destroyed, new one imported",
          s_connects == connects + 1 && s_keys_live == 1 && poll_message("offline", -1) && poll_message("online", -1));

    s_panel_wrong_id = true;
    run_task(1200); // the next poll's reply does not answer the CLU's last PDU
    check("reply to another PDU: connection closed, key destroyed", !s_socket_open && s_keys_live == 0 &&
                                                                        poll_message("offline", -1) &&
                                                                        status_is(false, 0));
    s_panel_wrong_id = false;
    run_task(2000);
    check("reconnected after 2 s: online", s_connects == connects + 2 && poll_message("online", -1));

    lua_run("satel_stop()");
    run_task(100);
    check("stop: the key destroyed", s_keys_live == 0 && !s_socket_open);
    s_panel_key = NULL;
}

// ---------------------------------------------------------------- helpers
/** @brief Run the connection task for @p duration_ms of the fake clock. */
static void run_task(int64_t duration_ms)
{
    s_slices_left = (int)(duration_ms / SLICE_MS);
    if (setjmp(s_task_exit) == 0) {
        satel_task(NULL);
    }
}

static void configure(const char *admin_code, int update_ms, bool encrypted, const char *key)
{
    char code[160];
    snprintf(code, sizeof code, "satel_config('%s', %d, '%s', %d, %s, '%s')", PANEL_ADDRESS, PANEL_PORT, admin_code,
             update_ms, encrypted ? "true" : "false", key);
    lua_run(code);
}

/**
 * @brief Take the next message: its kind is @p expected_kind (NULL: any) and, unless
 *        @p expected_value is -1, its error code or first bitmap byte is @p expected_value.
 */
static bool poll_message(const char *expected_kind, int expected_value)
{
    lua_run("kind, data = satel_poll(); value = type(data) == 'string' and data:byte(1) or data");
    lua_getglobal(s_lua, "kind");
    lua_getglobal(s_lua, "value");
    snprintf(s_message_kind, sizeof s_message_kind, "%s", lua_isstring(s_lua, -2) ? lua_tostring(s_lua, -2) : "");
    s_message_value = lua_isinteger(s_lua, -1) ? (int)lua_tointeger(s_lua, -1) : -1;
    lua_pop(s_lua, 2);
    if (!s_message_kind[0]) {
        return false;
    }
    return (!expected_kind || strcmp(s_message_kind, expected_kind) == 0) &&
           (expected_value == -1 || s_message_value == expected_value);
}

static bool no_message(void)
{
    poll_message(NULL, -1);
    return s_message_kind[0] == '\0';
}

static bool status_is(bool online, int last_error)
{
    lua_run("online, last_error = satel_status()");
    lua_getglobal(s_lua, "online");
    lua_getglobal(s_lua, "last_error");
    bool matches = lua_toboolean(s_lua, -2) == online && lua_tointeger(s_lua, -1) == last_error;
    lua_pop(s_lua, 2);
    return matches;
}

static void clear_requests(void)
{
    s_request_count = 0;
}

static bool requested(uint8_t command)
{
    for (int i = 0; i < s_request_count; i++) {
        if (s_requests[i] == command) {
            return true;
        }
    }
    return false;
}

static void lua_run(const char *code)
{
    if (luaL_dostring(s_lua, code) != LUA_OK) {
        printf("FAIL lua: %s\n", lua_tostring(s_lua, -1));
        failures++;
        lua_pop(s_lua, 1);
    }
}

// ---------------------------------------------------------------- fake panel
/** @brief One request as sent by the CLU (a frame, or a length byte + PDU): answer it. */
static void panel_receive(const uint8_t *bytes, size_t length)
{
    uint8_t frame[SATEL_PDU_MAX];
    size_t frame_length = length;
    memcpy(frame, bytes, length);
    if (s_panel_key) {
        uint8_t pdu[SATEL_PDU_MAX];
        size_t pdu_length = length - 1;
        memcpy(pdu, bytes + 1, pdu_length);
        satel_pdu_decrypt(panel_block, NULL, pdu, pdu_length);
        s_panel_session.id_r = s_panel_wrong_id ? (uint8_t)(pdu[4] ^ 0x01) : pdu[4]; // echoed in the reply
        frame_length = pdu_length - SATEL_PDU_HEADER;
        memcpy(frame, pdu + SATEL_PDU_HEADER, frame_length);
    }
    satel_decoder_t decoder = {0};
    for (size_t i = 0; i < frame_length; i++) {
        int payload_length = satel_decoder_push(&decoder, frame[i]);
        if (payload_length > 0) {
            panel_answer(decoder.payload, (size_t)payload_length);
            return;
        }
    }
    printf("FAIL panel: request without a valid frame\n");
    failures++;
}

static void panel_answer(const uint8_t *payload, size_t length)
{
    if (s_request_count < (int)sizeof s_requests) {
        s_requests[s_request_count++] = payload[0];
    }
    uint8_t reply[1 + BITMAP_LARGE] = {payload[0]};
    size_t reply_length = 1;
    switch (payload[0]) {
    case SATEL_CMD_ZONES_VIOLATION:
        memcpy(reply + 1, s_panel_inputs, s_panel_inputs_length);
        reply_length += s_panel_inputs_length;
        break;
    case SATEL_CMD_PARTITIONS_REALLY_ARMED:
        memcpy(reply + 1, s_panel_zones, sizeof s_panel_zones);
        reply_length += sizeof s_panel_zones;
        break;
    case SATEL_CMD_OUTPUTS_STATE:
        memcpy(reply + 1, s_panel_outputs, sizeof s_panel_outputs);
        reply_length += sizeof s_panel_outputs;
        break;
    default:
        memcpy(s_last_command, payload, length);
        s_last_command_length = length;
        reply[0] = SATEL_CMD_RESULT;
        reply[1] = s_panel_result;
        reply_length = 2;
        break;
    }
    if (!s_panel_answers) {
        return;
    }
    uint8_t frame[FRAME_CAPACITY];
    size_t frame_length = satel_frame_encode(reply, reply_length, frame, sizeof frame);
    if (s_panel_key) {
        static const uint8_t RANDOM[3] = {0x11, 0x22, 0x33};
        s_inbox_length += satel_pdu_wrap(&s_panel_session, RANDOM, frame, frame_length, panel_block, NULL,
                                         s_inbox + s_inbox_length, sizeof s_inbox - s_inbox_length);
        return;
    }
    memcpy(s_inbox + s_inbox_length, frame, frame_length);
    s_inbox_length += frame_length;
}

/** @brief satel_block_fn of the panel, on its own key. */
static void panel_block(void *context, bool decrypt, const uint8_t input[16], uint8_t output[16])
{
    uint8_t key[24];
    satel_key_derive(s_panel_key, key);
    fake_cipher(key, decrypt, input, output);
}

/** @brief A keyed, non-linear stand-in for AES (byte-wise: XOR, add the position, rotate). */
static void fake_cipher(const uint8_t key[24], bool decrypt, const uint8_t input[16], uint8_t output[16])
{
    uint8_t block[16];
    memcpy(block, input, sizeof block);
    for (int i = 0; i < 16; i++) {
        if (decrypt) {
            uint8_t rotated = (uint8_t)((block[i] >> 3) | (block[i] << 5));
            output[i] = (uint8_t)((uint8_t)(rotated - i - key[i + 8]) ^ key[i]);
        } else {
            uint8_t mixed = (uint8_t)((block[i] ^ key[i]) + i + key[i + 8]);
            output[i] = (uint8_t)((mixed << 3) | (mixed >> 5));
        }
    }
}

// ---------------------------------------------------------------- fakes: PSA
psa_status_t psa_import_key(const psa_key_attributes_t *attributes, const uint8_t *data, size_t data_length,
                            psa_key_id_t *key)
{
    if (attributes->type != PSA_KEY_TYPE_AES || attributes->bits != 192 || data_length != 24) {
        return PSA_ERROR_GENERIC_ERROR;
    }
    for (int i = 0; i < FAKE_KEYS; i++) {
        if (!s_key_used[i]) {
            s_key_used[i] = true;
            memcpy(s_keys[i], data, 24);
            s_keys_live++;
            *key = (psa_key_id_t)(i + 1);
            return PSA_SUCCESS;
        }
    }
    return PSA_ERROR_GENERIC_ERROR;
}

psa_status_t psa_destroy_key(psa_key_id_t key)
{
    if (key < 1 || key > FAKE_KEYS || !s_key_used[key - 1]) {
        return PSA_ERROR_GENERIC_ERROR;
    }
    s_key_used[key - 1] = false;
    s_keys_live--;
    return PSA_SUCCESS;
}

static psa_status_t fake_cipher_call(psa_key_id_t key, bool decrypt, const uint8_t *input, size_t input_length,
                                     uint8_t *output, size_t output_size, size_t *output_length)
{
    if (key < 1 || key > FAKE_KEYS || !s_key_used[key - 1] || input_length != 16 || output_size < 16) {
        return PSA_ERROR_GENERIC_ERROR;
    }
    fake_cipher(s_keys[key - 1], decrypt, input, output);
    *output_length = 16;
    return PSA_SUCCESS;
}

psa_status_t psa_cipher_encrypt(psa_key_id_t key, psa_algorithm_t algorithm, const uint8_t *input, size_t input_length,
                                uint8_t *output, size_t output_size, size_t *output_length)
{
    return fake_cipher_call(key, false, input, input_length, output, output_size, output_length);
}

psa_status_t psa_cipher_decrypt(psa_key_id_t key, psa_algorithm_t algorithm, const uint8_t *input, size_t input_length,
                                uint8_t *output, size_t output_size, size_t *output_length)
{
    return fake_cipher_call(key, true, input, input_length, output, output_size, output_length);
}

// ---------------------------------------------------------------- fakes: Lua runtime, clock
void clu_lua_register_ext(const luaL_Reg *fns, const char *src, size_t len, const char *name)
{
    s_registered_functions = fns;
    s_registered_source_length = len;
    s_registered_chunk_name = name;
}

int64_t esp_timer_get_time(void)
{
    return s_now_ms * 1000;
}

/** @brief One slice of the task: the clock moves on; when the run's slices are used up, leave the task. */
static void pass_slice(void)
{
    if (s_slices_left-- <= 0) {
        longjmp(s_task_exit, 1);
    }
    s_now_ms += SLICE_MS;
}

// ---------------------------------------------------------------- fakes: FreeRTOS
QueueHandle_t xQueueCreate(UBaseType_t len, UBaseType_t item)
{
    if (item > FAKE_ITEM_MAX) {
        printf("FAIL queue item of %u bytes too large for the fake\n", item);
        failures++;
    }
    s_message_queue.capacity = len < FAKE_QUEUE_CAPACITY ? len : FAKE_QUEUE_CAPACITY;
    s_message_queue.item_size = item;
    return &s_message_queue;
}

BaseType_t xQueueSend(QueueHandle_t q, const void *item, TickType_t wait)
{
    if ((UBaseType_t)q->count == q->capacity) {
        return pdFALSE;
    }
    memcpy(q->items[(q->head + q->count) % FAKE_QUEUE_CAPACITY], item, q->item_size);
    q->count++;
    return pdTRUE;
}

BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t wait)
{
    if (q->count == 0) {
        return pdFALSE;
    }
    memcpy(item, q->items[q->head], q->item_size);
    q->head = (q->head + 1) % FAKE_QUEUE_CAPACITY;
    q->count--;
    return pdTRUE;
}

BaseType_t xQueueReset(QueueHandle_t q)
{
    q->count = 0;
    q->head = 0;
    return pdPASS;
}

BaseType_t xTaskCreate(void (*fn)(void *), const char *name, uint32_t stack, void *arg, UBaseType_t prio,
                       TaskHandle_t *h)
{
    s_task_name = name;
    s_task_stack = stack;
    s_tasks_created++;
    return pdPASS;
}

void vTaskDelay(TickType_t t)
{
    pass_slice();
}

// ---------------------------------------------------------------- fakes: sockets
static int host_fcntl(int fd, int command, ...)
{
    return 0;
}

int host_socket(int domain, int type, int proto)
{
    s_sockets_created++;
    s_socket_open = true;
    return PANEL_SOCKET;
}

int host_connect(int s, const struct sockaddr *a, socklen_t len)
{
    s_connects++;
    memcpy(&s_connect_address, a, sizeof s_connect_address);
    if (s_connect_errno) {
        errno = s_connect_errno;
        return -1;
    }
    return 0;
}

int host_getsockopt(int s, int level, int opt, void *v, socklen_t *len)
{
    memcpy(v, &s_pending_socket_error, sizeof s_pending_socket_error);
    return 0;
}

/** @brief Write wait (connect in progress): writable at once. Read wait: one slice; readable with data or EOF. */
int host_select(int n, fd_set *r, fd_set *w, fd_set *e, struct timeval *tv)
{
    if (!r) {
        return 1;
    }
    pass_slice();
    return s_inbox_length || s_peer_closed ? 1 : 0;
}

ssize_t host_recv(int s, void *buf, size_t len, int flags)
{
    if (!s_inbox_length) {
        return s_peer_closed ? 0 : -1;
    }
    size_t taken = s_inbox_length < len ? s_inbox_length : len;
    memcpy(buf, s_inbox, taken);
    memmove(s_inbox, s_inbox + taken, s_inbox_length - taken);
    s_inbox_length -= taken;
    return (ssize_t)taken;
}

ssize_t host_send(int s, const void *buf, size_t len, int flags)
{
    s_last_send_length = len;
    s_last_send_first_byte = ((const uint8_t *)buf)[0];
    panel_receive(buf, len);
    return (ssize_t)len;
}

int host_close(int s)
{
    s_closes++;
    s_socket_open = false;
    s_inbox_length = 0;
    s_peer_closed = false;
    s_panel_session = (satel_session_t){0};
    return 0;
}
