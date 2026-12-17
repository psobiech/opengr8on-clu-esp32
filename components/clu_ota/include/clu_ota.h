/**
 * @file clu_ota.h
 * @brief Password-protected firmware update over HTTP (POST /ota), settings update (POST /cfg), log stream
 * (GET /log) and rollback confirmation.
 *
 * The application image (release asset opengr8on-clu-<board>-<version>-ota.bin = the build's
 * opengr8on_clu_esp32.bin, not the merged full image) is streamed into the
 * next OTA slot, verified by ESP-IDF (header, chip, SHA-256), checked to be this project's
 * firmware, made the boot partition, and the CLU restarts:
 *
 *     curl -u ota:PASSWORD --data-binary @opengr8on-clu-gate-v1.0.0-ota.bin http://CLU_IP:8080/ota
 *
 * POST /cfg replaces the settings partition "cfg" (the image tools/mknvs.py builds, exactly the
 * partition size) and restarts, so the MQTT broker, WiFi etc. can be changed without USB:
 *
 *     curl -u ota:PASSWORD --data-binary @cfg.bin http://CLU_IP:8080/cfg
 *
 * The image must carry an ota_pass of 8..64 bytes (mknvs.py --ota-pass); otherwise the old
 * settings are written back and the request fails, so a wrong image cannot lock updates out.
 * The new password applies after the restart.
 *
 * GET /log streams the log (the telnet console's buffer, CONFIG_CLU_TELNET; 404 without it): the
 * buffered history, then live, as chunked text/plain with CR LF line ends; an idle stream sends one
 * NUL byte every 2 s. One viewer at a time: a new one ends the older stream (a clean end of the
 * response). Runs in a task of its own, so updates keep working while the log is open:
 *
 *     curl -N -u ota:PASSWORD http://CLU_IP:8080/log
 *
 * GET / serves an upload page (same origin, any browser). With a CORS origin set, a page from that
 * origin (the hosted web flasher) may call POST /ota too, as far as the browser lets an HTTPS page
 * reach a LAN HTTP address (Chrome: Local Network Access permission).
 *
 * HTTP Basic auth: the user name is ignored, the password must match. A wrong password costs
 * ~2 s (the server handles one request at a time). Plain HTTP: the password crosses the LAN in
 * clear text.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/** @brief OTA server configuration. */
typedef struct {
    uint16_t port;        /**< TCP port of the HTTP server. */
    const char *password; /**< 8..64 characters; NULL / "" = OTA off (server not started). */
    const char *cors_origin; /**< Origin allowed to POST /ota from a browser (CORS), NULL / "" = none. */
} clu_ota_cfg_t;

/**
 * @brief Start the HTTP server with POST /ota, POST /cfg and GET /log (after esp_netif_init()).
 *
 * @param cfg Configuration (the password is copied).
 * @return true when OTA updates are on; false without a (valid) password or when the server
 *         cannot start.
 */
bool clu_ota_start(const clu_ota_cfg_t *cfg);

/**
 * @brief Keep a fresh OTA image still pending verification (CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE):
 * call once the network is up (repeated calls are ignored).
 *
 * The image is marked valid after 60 s of uptime, or earlier on a restart on purpose
 * (esp_restart(): OM reset, MQTT restart, the next update). An image that never reaches the
 * network, or panics / hits a watchdog before then, is rolled back by the bootloader.
 */
void clu_ota_confirm(void);
