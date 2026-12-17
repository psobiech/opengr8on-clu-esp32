/**
 * @file clu_telnet.h
 * @brief Log console over telnet (TCP, read-only).
 *
 * Every ESP_LOG line (incl. Lua print/Debug) is still printed on UART and also kept in a RAM ring
 * buffer, streamed to connected telnet/nc clients. A new client first gets the buffered history.
 * Other readers (the OTA server's GET /log) read the same buffer with clu_telnet_reader_start() and
 * clu_telnet_read().
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** @brief Smallest buffer clu_telnet_read() fills (room for the "bytes dropped" notice). */
#define CLU_TELNET_READ_MIN 64

/** @brief Telnet console configuration. */
typedef struct {
    uint16_t port;        /**< TCP port (23). */
    int max_clients;      /**< Concurrent clients. */
    int history;          /**< Ring buffer bytes. */
    const char *allow;    /**< "", "a.b.c.d" or "a.b.c.d/nn": peers allowed to connect. */
} clu_telnet_cfg_t;

/**
 * @brief Install the log hook; logs from here on are captured.
 *
 * Call early, before the network.
 *
 * @param cfg Configuration (copied; the `allow` string must stay valid).
 */
void clu_telnet_init(const clu_telnet_cfg_t *cfg);

/** @brief Start the TCP server task (after the netif is up). */
void clu_telnet_start(void);

/**
 * @brief Where a new log reader starts: the oldest complete line of the buffered history.
 *
 * @param[out] read_position Absolute position for clu_telnet_read().
 * @return false when the log is not captured (CONFIG_CLU_TELNET off, or no memory for the buffer).
 */
bool clu_telnet_reader_start(uint64_t *read_position);

/**
 * @brief Copy what was logged since @p read_position (CR LF line ends) and advance it; any task.
 *
 * A reader that fell behind gets "[... N bytes dropped]" first, then the oldest data still buffered.
 *
 * @param capacity At least CLU_TELNET_READ_MIN bytes.
 * @return Bytes written to @p destination; 0 = nothing new (or the log is not captured).
 */
size_t clu_telnet_read(uint64_t *read_position, char *destination, size_t capacity);
