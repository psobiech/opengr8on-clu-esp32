// Host tests for the RS485 transport (tfbus_uart.c) against a fake ESP-IDF UART driver: TX is
// recorded, RX bytes arrive on a simulated clock (esp_timer_get_time), so timeouts and
// split replies can be scripted.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "driver/uart.h"
#include "esp_timer.h"
#include "freertos/queue.h"
#include "tfbus_frame.h"
#include "tfbus_uart.h"

#include "../../components/tfbus_uart/tfbus_uart.c"

static int failures;
#define BITS_PER_BYTE_TEST 10 // 8N1

static void check(const char *name, int cond)
{
    printf("%s %s\n", cond ? "ok  " : "FAIL", name);
    failures += !cond;
}

// ---------------------------------------------------------------- fake UART
static int64_t s_now_us;
int64_t esp_timer_get_time(void) { return s_now_us; }

static struct {
    int port, rxbuf, baud, tx, rx, rts, mode, rx_timeout, event_queue_length;
} s_cfg;

// UART driver event queue: events the test injects, read back through xQueueReceive().
struct host_queue {
    uart_event_t events[16];
    size_t count, next;
};
static struct host_queue s_event_queue;

static void inject_event(uart_event_type_t type)
{
    s_event_queue.events[s_event_queue.count++] = (uart_event_t){.type = type};
}

BaseType_t xQueueReceive(QueueHandle_t q, void *item, TickType_t wait)
{
    if (q != &s_event_queue || s_event_queue.next == s_event_queue.count) {
        return pdFALSE;
    }
    memcpy(item, &s_event_queue.events[s_event_queue.next++], sizeof(uart_event_t));
    return pdTRUE;
}
static uint8_t s_tx[256];
static size_t s_txlen;
static int s_flushes;
static bool s_short_write;

// RX bytes with their arrival time; s_rxpos = next unread byte.
static uint8_t s_rx[512];
static int64_t s_rx_at[512];
static size_t s_nrx, s_rxpos;

esp_err_t uart_driver_install(uart_port_t n, int rx, int tx, int qsize, void *q, int flags)
{
    s_cfg.port = n;
    s_cfg.rxbuf = rx;
    s_cfg.event_queue_length = qsize;
    if (q) {
        *(QueueHandle_t *)q = &s_event_queue;
    }
    return ESP_OK;
}
esp_err_t uart_param_config(uart_port_t n, const uart_config_t *c)
{
    s_cfg.baud = c->baud_rate;
    return ESP_OK;
}
esp_err_t uart_set_pin(uart_port_t n, int tx, int rx, int rts, int cts)
{
    s_cfg.tx = tx, s_cfg.rx = rx, s_cfg.rts = rts;
    return ESP_OK;
}
esp_err_t uart_set_mode(uart_port_t n, uart_mode_t mode)
{
    s_cfg.mode = mode;
    return ESP_OK;
}
esp_err_t uart_set_rx_timeout(uart_port_t n, uint8_t symbols)
{
    s_cfg.rx_timeout = symbols;
    return ESP_OK;
}
esp_err_t uart_flush_input(uart_port_t n)
{
    s_flushes++;
    while (s_rxpos < s_nrx && s_rx_at[s_rxpos] <= s_now_us) {
        s_rxpos++; // stale bytes already received are dropped
    }
    return ESP_OK;
}

static void rx_at(int64_t delay_us, const uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        s_rx[s_nrx] = b[i];
        s_rx_at[s_nrx++] = s_now_us + delay_us;
    }
}

int uart_write_bytes(uart_port_t n, const void *src, size_t len)
{
    memcpy(s_tx + s_txlen, src, len);
    s_txlen += len;
    return s_short_write ? (int)len - 1 : (int)len;
}
esp_err_t uart_wait_tx_done(uart_port_t n, TickType_t ticks) { return ESP_OK; }

static size_t arrived(void)
{
    size_t k = s_rxpos;
    while (k < s_nrx && s_rx_at[k] <= s_now_us) {
        k++;
    }
    return k - s_rxpos;
}

esp_err_t uart_get_buffered_data_len(uart_port_t n, size_t *size)
{
    *size = arrived();
    return ESP_OK;
}

static int s_reads;
int uart_read_bytes(uart_port_t n, void *buf, uint32_t len, TickType_t ticks)
{
    s_reads++;
    if (!arrived()) {
        int64_t until = s_now_us + (int64_t)ticks * 1000;
        if (s_rxpos < s_nrx && s_rx_at[s_rxpos] <= until) {
            s_now_us = s_rx_at[s_rxpos]; // woken by the first byte
        } else {
            s_now_us = until;
            return 0;
        }
    }
    size_t a = arrived();
    size_t k = a < len ? a : len;
    memcpy(buf, s_rx + s_rxpos, k);
    s_rxpos += k;
    return (int)k;
}

static void reset(void)
{
    s_txlen = 0;
    s_nrx = s_rxpos = 0;
    s_short_write = false;
}

/** @brief Drop the installed local endpoints (tfbus_uart.c is included, its state is reachable). */
static void clear_local_endpoints(void)
{
    s_nlocal = 0;
}

// Local endpoint (on-board modules): answers STATUS_POLL to address 5, owns address 6 without a
// reply, records what it saw.
static int s_local_calls;
static uint8_t s_local_last[TFBUS_MAX_FRAME];
static int fake_local(const uint8_t *tx, size_t txlen, uint8_t *rx, size_t rxcap)
{
    s_local_calls++;
    memcpy(s_local_last, tx, txlen < sizeof s_local_last ? txlen : sizeof s_local_last);
    if (tx[1] == 5 && rxcap >= 4) {
        memcpy(rx, (const uint8_t[]){0xaa, 0x00, 0x01, 0xab}, 4);
        return 4;
    }
    return tx[1] == 6 ? -1 : 0;
}

// Second endpoint: owns address 9.
static int s_local2_calls;
static int fake_local2(const uint8_t *tx, size_t txlen, uint8_t *rx, size_t rxcap)
{
    s_local2_calls++;
    if (tx[1] == 9 && rxcap >= 4) {
        memcpy(rx, (const uint8_t[]){0xaa, 0x00, 0x01, 0xab}, 4);
        return 4;
    }
    return 0;
}

// Endpoint with an unaddressed local module: answers DISCOVER.
static int fake_local_discover(const uint8_t *tx, size_t txlen, uint8_t *rx, size_t rxcap)
{
    (void)txlen;
    if (tx[2] != TFBUS_T_DISCOVER || rxcap < 4) {
        return 0;
    }
    memcpy(rx, (const uint8_t[]){0xaa, 0x00, 0x01, 0xab}, 4);
    return 4;
}

// Module -> CLU frame: aa 00 len payload xor
static size_t reply(uint8_t *out, const uint8_t *pl, size_t n)
{
    out[0] = TFBUS_START;
    out[1] = TFBUS_CLU_ADDR;
    out[2] = (uint8_t)(n + 1);
    memcpy(out + 3, pl, n);
    out[3 + n] = tfbus_xor(out, 3 + n);
    return 4 + n;
}

int main(void)
{
    uint8_t f[TFBUS_MAX_FRAME], rx[TFBUS_MAX_FRAME], r[TFBUS_MAX_FRAME];
    size_t fl = tfbus_status_poll(f, sizeof f, 5);
    static const uint8_t pl[] = {0x03, 0x00, 0x01, 0x01, 0x01};
    size_t rl = reply(r, pl, sizeof pl);

    check("send before init -> ESP_ERR_INVALID_STATE", tfbus_uart_send(f, fl) == ESP_ERR_INVALID_STATE);
    check("transact before init -> -1", tfbus_uart_transact(f, fl, rx, sizeof rx, 20) == -1);

    tfbus_uart_cfg_t cfg = {.uart_num = 2, .tx_pin = 17, .rx_pin = 16, .de_pin = 4, .baud = 115200};
    check("init", tfbus_uart_init(&cfg) == ESP_OK);
    check("init: UART2 at 115200, pins tx/rx/DE(RTS), RS485 half duplex, 3-symbol RX timeout",
          s_cfg.port == 2 && s_cfg.baud == 115200 && s_cfg.tx == 17 && s_cfg.rx == 16 && s_cfg.rts == 4 &&
              s_cfg.mode == UART_MODE_RS485_HALF_DUPLEX && s_cfg.rx_timeout == 3 && s_cfg.rxbuf == 512);

    // reply 2 ms after the request, stale input before it is flushed
    reset();
    rx_at(0, (const uint8_t[]){0x55, 0x66}, 2);
    rx_at(2000, r, rl);
    int flushes = s_flushes;
    int64_t t0 = s_now_us;
    int n = tfbus_uart_transact(f, fl, rx, sizeof rx, 20);
    check("transact: request sent, stale input flushed",
          s_txlen == fl && memcmp(s_tx, f, fl) == 0 && s_flushes == flushes + 1);
    check("transact: reply returned as soon as complete (not after the timeout)",
          n == (int)rl && memcmp(rx, r, rl) == 0 && s_now_us - t0 == 2000);

    // reply arriving byte by byte
    reset();
    for (size_t i = 0; i < rl; i++) {
        rx_at(1000 + 100 * (int64_t)i, r + i, 1);
    }
    n = tfbus_uart_transact(f, fl, rx, sizeof rx, 20);
    check("transact: reply split over many reads", n == (int)rl && memcmp(rx, r, rl) == 0);

    // two replies in one burst: the first one wins
    reset();
    uint8_t two[2 * TFBUS_MAX_FRAME];
    size_t tl = reply(two, pl, sizeof pl);
    tl += reply(two + tl, (const uint8_t[]){0x09}, 1);
    rx_at(1000, two, tl);
    n = tfbus_uart_transact(f, fl, rx, sizeof rx, 20);
    check("transact: first reply of a burst kept", n == (int)rl && memcmp(rx, r, rl) == 0);

    // more than one chunk buffered at once (64-byte reads): noise, then the reply
    reset();
    uint8_t big[100];
    memset(big, 0x11, sizeof big);
    rx_at(500, big, sizeof big);
    rx_at(500, r, rl);
    n = tfbus_uart_transact(f, fl, rx, sizeof rx, 20);
    check("transact: reply found after >64 bytes of noise", n == (int)rl && memcmp(rx, r, rl) == 0);

    // frame for another address (module -> module), then silence -> timeout
    reset();
    uint8_t other[TFBUS_MAX_FRAME];
    size_t ol = tfbus_status_poll(other, sizeof other, 7);
    rx_at(1000, other, ol);
    t0 = s_now_us;
    n = tfbus_uart_transact(f, fl, rx, sizeof rx, 20);
    check("transact: frames not addressed to the CLU ignored, timeout -> 0", n == 0 && s_now_us - t0 >= 20000);

    // reply larger than the caller's buffer
    reset();
    rx_at(1000, r, rl);
    n = tfbus_uart_transact(f, fl, rx, rl - 1, 20);
    check("transact: reply larger than rxcap ignored -> 0", n == 0);

    // no answer at all
    reset();
    t0 = s_now_us;
    n = tfbus_uart_transact(f, fl, rx, sizeof rx, 20);
    check("transact: silence -> 0 after the timeout and the late reply guard", n == 0 && s_now_us - t0 == 20000 + 2000);

    // late reply guard: a reply just after the timeout is dropped, not taken as the next frame's
    tfbus_uart_stats_t stats;
    reset();
    rx_at(21000, r, rl);
    n = tfbus_uart_transact(f, fl, rx, sizeof rx, 20);
    check("late reply: request timed out -> 0", n == 0);
    static const uint8_t other_payload[] = {0x01, 0x02};
    uint8_t next_reply[TFBUS_MAX_FRAME];
    size_t next_reply_length = reply(next_reply, other_payload, sizeof other_payload);
    s_nrx = s_rxpos = 0;
    rx_at(1000, next_reply, next_reply_length);
    n = tfbus_uart_transact(f, fl, rx, sizeof rx, 20);
    check("late reply: dropped and counted, the next frame gets its own reply",
          n == (int)next_reply_length && memcmp(rx, next_reply, next_reply_length) == 0 &&
              tfbus_uart_stats(&stats) && stats.late_replies == 1);
    reset();
    for (int i = 0; i < 500; i++) {
        rx_at(100 * (int64_t)i, (const uint8_t[]){0x11}, 1); // noise for 50 ms
    }
    t0 = s_now_us;
    n = tfbus_uart_transact(f, fl, rx, sizeof rx, 20);
    int64_t max_frame_us = (int64_t)TFBUS_MAX_FRAME * BITS_PER_BYTE_TEST * 1000000 / 115200;
    check("late reply guard: bounded on a jammed line", n == 0 && s_now_us - t0 <= 20000 + 2000 + max_frame_us + 1000);

    // broadcast that got garbled bytes back (collision): logged, 0
    reset();
    size_t dl = tfbus_discover(f, sizeof f);
    rx_at(1000, (const uint8_t[]){0xaa, 0x00, 0x08, 0x12, 0x34}, 5);
    n = tfbus_uart_transact(f, dl, rx, sizeof rx, 40);
    check("transact: garbled reply to a broadcast -> 0", n == 0);

    // collect (DISCOVER): every reply of the window, like the real CLU (capture: a panel at 369 ms,
    // a RELAY at 577 ms, both addressed)
    tfbus_uart_reply_t replies[4];
    bool garbled = true;
    uint8_t panel_reply[TFBUS_MAX_FRAME], relay_reply[TFBUS_MAX_FRAME];
    size_t panel_length = reply(panel_reply, (const uint8_t[]){0x7a, 0xf7, 0x05, 0x0f, 0x03, 0x03, 0x04}, 7);
    size_t relay_length = reply(relay_reply, (const uint8_t[]){0x0b, 0xfb, 0x5e, 0x87, 0x15, 0x02, 0x02}, 7);
    reset();
    rx_at(369000, panel_reply, panel_length);
    rx_at(577000, relay_reply, relay_length);
    t0 = s_now_us;
    n = tfbus_uart_collect(f, dl, replies, 4, 1000, &garbled);
    check("collect: both replies kept in order, request sent",
          n == 2 && replies[0].length == panel_length && memcmp(replies[0].frame, panel_reply, panel_length) == 0 &&
              replies[1].length == relay_length && memcmp(replies[1].frame, relay_reply, relay_length) == 0 &&
              s_txlen == dl && !garbled);
    check("collect: listens for the whole window", s_now_us - t0 >= 1000000);
    reset();
    rx_at(369000, panel_reply, panel_length);
    rx_at(577000, relay_reply, relay_length);
    n = tfbus_uart_collect(f, dl, replies, 1, 1000, &garbled);
    check("collect: replies beyond max_replies dropped (not garbled)",
          n == 1 && memcmp(replies[0].frame, panel_reply, panel_length) == 0 && !garbled);
    reset();
    rx_at(300000, (const uint8_t[]){0x12, 0x34, 0x56}, 3); // remains of two replies on top of each other
    rx_at(577000, relay_reply, relay_length);
    n = tfbus_uart_collect(f, dl, replies, 4, 1000, &garbled);
    check("collect: colliding bytes -> garbled, the clean reply still kept", n == 1 && garbled &&
                                                                             replies[0].length == relay_length);
    reset();
    n = tfbus_uart_collect(f, dl, replies, 4, 1000, &garbled);
    check("collect: silence -> 0, not garbled", n == 0 && !garbled);
    clear_local_endpoints();
    tfbus_uart_add_local(fake_local_discover);
    reset();
    rx_at(577000, relay_reply, relay_length);
    t0 = s_now_us;
    n = tfbus_uart_collect(f, dl, replies, 4, 1000, &garbled);
    check("collect: local reply returned at once, nothing on the wire (wire modules answer a later DISCOVER)",
          n == 1 && replies[0].length == 4 && s_txlen == 0 && s_now_us == t0);
    clear_local_endpoints();

    // UART write failure
    reset();
    s_short_write = true;
    check("send: short write -> ESP_FAIL", tfbus_uart_send(f, fl) == ESP_FAIL);
    check("transact: send failure -> -1", tfbus_uart_transact(f, fl, rx, sizeof rx, 20) == -1);

    // local endpoint
    clear_local_endpoints();
    tfbus_uart_add_local(fake_local);
    reset();
    s_local_calls = 0;
    fl = tfbus_status_poll(f, sizeof f, 5);
    n = tfbus_uart_transact(f, fl, rx, sizeof rx, 20);
    check("local: frame for a local module answered locally, nothing on the wire",
          n == 4 && rx[0] == 0xaa && rx[2] == 0x01 && s_txlen == 0 && s_local_calls == 1 && tfbus_uart_last_local());
    reset();
    size_t f6l = tfbus_status_poll(other, sizeof other, 6);
    t0 = s_now_us;
    n = tfbus_uart_transact(other, f6l, rx, sizeof rx, 20);
    check("local: owned without a reply -> 0 at once, nothing on the wire",
          n == 0 && s_txlen == 0 && s_now_us == t0);
    reset();
    size_t f7l = tfbus_status_poll(other, sizeof other, 7);
    rx_at(1000, r, rl);
    n = tfbus_uart_transact(other, f7l, rx, sizeof rx, 20);
    check("local: other frames go on the wire", n == (int)rl && s_txlen == f7l && !tfbus_uart_last_local());
    reset();
    s_local_calls = 0;
    size_t rstl = tfbus_reset(f, sizeof f, TFBUS_BROADCAST);
    check("local: send() shows the frame to the local endpoint and puts it on the wire",
          tfbus_uart_send(f, rstl) == ESP_OK && s_local_calls == 1 && memcmp(s_local_last, f, rstl) == 0 &&
              s_txlen == rstl);
    clear_local_endpoints();

    // several endpoints: offered in order, the first owner answers; all hear broadcasts
    check("add_local: NULL refused", !tfbus_uart_add_local(NULL));
    check("add_local: two endpoints", tfbus_uart_add_local(fake_local) && tfbus_uart_add_local(fake_local2));
    reset();
    s_local_calls = s_local2_calls = 0;
    n = tfbus_uart_transact(f, tfbus_status_poll(f, sizeof f, 5), rx, sizeof rx, 20);
    check("endpoints: first owner answers, the next not asked", n == 4 && s_local_calls == 1 && !s_local2_calls);
    n = tfbus_uart_transact(f, tfbus_status_poll(f, sizeof f, 9), rx, sizeof rx, 20);
    check("endpoints: second answers what the first does not own", n == 4 && s_local_calls == 2 &&
                                                                       s_local2_calls == 1 && s_txlen == 0);
    s_local_calls = s_local2_calls = 0;
    tfbus_uart_send(f, tfbus_reset(f, sizeof f, TFBUS_BROADCAST));
    check("endpoints: send() shows the frame to all", s_local_calls == 1 && s_local2_calls == 1);
    check("add_local: at most 4", tfbus_uart_add_local(fake_local2) && tfbus_uart_add_local(fake_local2) &&
                                      !tfbus_uart_add_local(fake_local2));

    // no wire: only the endpoints answer, nothing goes out
    const tfbus_uart_cfg_t nowire = {.uart_num = -1};
    check("no wire: init without a UART", tfbus_uart_init(&nowire) == ESP_OK);
    reset();
    t0 = s_now_us;
    n = tfbus_uart_transact(other, tfbus_status_poll(other, sizeof other, 7), rx, sizeof rx, 20);
    check("no wire: unowned frame -> no reply at once, nothing sent", n == 0 && s_txlen == 0 && s_now_us == t0);
    check("no wire: local module still answers", tfbus_uart_transact(f, tfbus_status_poll(f, sizeof f, 5), rx,
                                                                     sizeof rx, 20) == 4);
    check("no wire: send OK, nothing sent", tfbus_uart_send(f, tfbus_discover(f, sizeof f)) == ESP_OK && s_txlen == 0);
    clear_local_endpoints();

    // no DE pin (auto-direction transceiver, KinCony F8 / A8v3): plain UART mode, because RS485
    // half-duplex mode resets the RX FIFO after TX and wiped the first byte of a fast reply
    const tfbus_uart_cfg_t auto_direction = {.uart_num = 1, .tx_pin = 16, .rx_pin = 17, .de_pin = -1, .baud = 115200};
    check("auto-direction: init", tfbus_uart_init(&auto_direction) == ESP_OK);
    check("auto-direction: plain UART mode, no RTS", s_cfg.mode == UART_MODE_UART && s_cfg.rts == -1);
    fl = tfbus_status_poll(f, sizeof f, 5);
    reset();
    rx_at(100, f, fl); // our own frame comes back
    rx_at(400, r, rl);
    n = tfbus_uart_transact(f, fl, rx, sizeof rx, 20);
    check("auto-direction: echo skipped, reply kept", n == (int)rl && memcmp(rx, r, rl) == 0);
    reset();
    for (size_t i = 0; i < fl; i++) {
        rx_at(100 + 10 * (int64_t)i, f + i, 1);
    }
    for (size_t i = 0; i < rl; i++) {
        rx_at(400 + 10 * (int64_t)i, r + i, 1);
    }
    n = tfbus_uart_transact(f, fl, rx, sizeof rx, 20);
    check("auto-direction: echo and reply byte by byte", n == (int)rl && memcmp(rx, r, rl) == 0);
    reset();
    rx_at(50, r, rl); // no echo: the reply's TFBUS_START matches the request's, then it differs
    n = tfbus_uart_transact(f, fl, rx, sizeof rx, 20);
    check("auto-direction: no echo, fast reply keeps its first byte", n == (int)rl && memcmp(rx, r, rl) == 0);
    reset();
    rx_at(100, f, 2); // echo cut short by the reply
    rx_at(150, r, rl);
    n = tfbus_uart_transact(f, fl, rx, sizeof rx, 20);
    check("auto-direction: partial echo, reply still kept", n == (int)rl && memcmp(rx, r, rl) == 0);
    reset();
    dl = tfbus_discover(f, sizeof f);
    rx_at(100, f, dl);
    rx_at(369000, panel_reply, panel_length);
    n = tfbus_uart_collect(f, dl, replies, 4, 1000, &garbled);
    check("auto-direction: collect skips the echo, not garbled",
          n == 1 && memcmp(replies[0].frame, panel_reply, panel_length) == 0 && !garbled);
    reset();
    rx_at(100, f, dl);
    n = tfbus_uart_collect(f, dl, replies, 4, 1000, &garbled);
    check("auto-direction: only the echo -> 0, not garbled", n == 0 && !garbled);
    reset();
    const uint8_t ack_reply[] = {0xaa, 0x00, 0x01, 0xab};
    const uint8_t stray_byte = 0x55;
    rx_at(369000, ack_reply, sizeof ack_reply); // no echo: the reply's TFBUS_START is held back first
    rx_at(577000, &stray_byte, 1);
    n = tfbus_uart_collect(f, dl, replies, 4, 1000, &garbled);
    check("auto-direction: no echo, reply's first byte counted as received: a stray byte -> garbled, reply kept",
          n == 1 && replies[0].length == sizeof ack_reply && memcmp(replies[0].frame, ack_reply, sizeof ack_reply) == 0 &&
              garbled);
    reset();
    size_t assign_length = tfbus_addr_assign(f, sizeof f, 0x12345678, 5);
    rx_at(100, f, 3); // AA FF 02: echo cut short; its type byte read as a length (9) would hold the reply back
    rx_at(150, ack_reply, sizeof ack_reply);
    n = tfbus_uart_transact(f, assign_length, rx, sizeof rx, 20);
    check("auto-direction: broken echo dropped, short reply behind it kept",
          n == (int)sizeof ack_reply && memcmp(rx, ack_reply, sizeof ack_reply) == 0);

    // Bus load: STATUS_POLL every 10 ms, answered 2 ms later. Echo (auto-direction) is not wire
    // traffic of its own. 10 s windows: wire = bytes * 10 bits at 115200, busy = request to reply.
    tfbus_uart_load_t load;
    check("load: wire, no window completed yet", tfbus_uart_init(&cfg) == ESP_OK && !tfbus_uart_load(&load));
    fl = tfbus_status_poll(f, sizeof f, 5);
    bool all_replied = true;
    for (int poll = 0; poll <= 1000; poll++) {
        reset();
        int64_t poll_start_us = s_now_us;
        rx_at(2000, r, rl);
        all_replied = all_replied && tfbus_uart_transact(f, fl, rx, sizeof rx, 20) == (int)rl;
        s_now_us = poll_start_us + 10000;
    }
    // The 1001st poll ends the window at 10.002 s: (fl + rl) * 1001 * 10 bits at 115200 / 10.002 s
    int64_t expected_wire_permille = (int64_t)(fl + rl) * 1001 * BITS_PER_BYTE_TEST * 1000000 / 115200 * 1000 /
                                     10002000;
    check("load: wire and busy permille of the window",
          all_replied && tfbus_uart_load(&load) && load.wire_permille == expected_wire_permille &&
              load.busy_permille == 200);
    s_now_us += 25 * 1000 * 1000;
    check("load: no traffic for two windows -> 0", tfbus_uart_load(&load) && load.wire_permille == 0 &&
                                                       load.busy_permille == 0);
    // unanswered polls hold the bus for the whole timeout: the first closes the idle window,
    // 500 more fill the next one
    for (int poll = 0; poll <= 500; poll++) {
        reset();
        tfbus_uart_transact(f, fl, rx, sizeof rx, 20);
    }
    check("load: timeouts count as busy", tfbus_uart_load(&load) && load.busy_permille == 1000);
    // auto-direction: the reply's TFBUS_START, held back as possible echo, is wire traffic; a full
    // echo of our own frame is not (the request already counts it)
    for (int echoed = 0; echoed <= 1; echoed++) {
        tfbus_uart_init(&auto_direction);
        all_replied = true;
        for (int poll = 0; poll <= 1000; poll++) {
            reset();
            int64_t poll_start_us = s_now_us;
            if (echoed) {
                rx_at(100, f, fl);
            }
            rx_at(2000, r, rl);
            all_replied = all_replied && tfbus_uart_transact(f, fl, rx, sizeof rx, 20) == (int)rl;
            s_now_us = poll_start_us + 10000;
        }
        check(echoed ? "load: auto-direction, echo not counted, reply fully counted"
                     : "load: auto-direction, no echo, reply's first byte counted",
              all_replied && tfbus_uart_load(&load) && load.wire_permille == expected_wire_permille &&
                  load.busy_permille == 200);
    }
    check("load: no wire -> none", tfbus_uart_init(&nowire) == ESP_OK && !tfbus_uart_load(&load));

    // UART receive errors from the driver's event queue, counted before the next frame goes out
    check("stats: no wire -> none", !tfbus_uart_stats(&stats));
    check("stats: event queue installed", tfbus_uart_init(&cfg) == ESP_OK && s_cfg.event_queue_length > 0);
    check("stats: zero after init", tfbus_uart_stats(&stats) && stats.late_replies == 0 && stats.rx_overflows == 0 &&
                                        stats.frame_errors == 0 && stats.breaks == 0);
    inject_event(UART_DATA);
    inject_event(UART_FIFO_OVF);
    inject_event(UART_BUFFER_FULL);
    inject_event(UART_FRAME_ERR);
    inject_event(UART_BREAK);
    reset();
    tfbus_uart_send(f, fl);
    check("stats: overflows, framing errors, breaks counted; data events ignored",
          tfbus_uart_stats(&stats) && stats.rx_overflows == 2 && stats.frame_errors == 1 && stats.breaks == 1 &&
              s_event_queue.next == s_event_queue.count);

    printf("\n%s (%d failures)\n", failures ? "FAILED" : "PASSED", failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
