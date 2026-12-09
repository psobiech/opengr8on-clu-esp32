/**
 * @file clu_satel.h
 * @brief GATE ALARM objects: Satel (class 103), SatelZone (100), SatelInput (101), SatelOutput (102),
 *        satel.lua.
 *
 * C side: one task keeps the TCP connection to the ETHM-1 / ETHM-1 Plus module of a Satel INTEGRA
 * panel (integration protocol, optionally encrypted), polls inputs, partitions and outputs every
 * UpdateTime and sends the arm / disarm / output commands queued by the scripts. State changes reach
 * Lua through one queue, polled by satel.lua at every SYSTEM.Loop.
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Register the Lua side (satel.lua). Call before clu_lua_start(). */
void clu_satel_init(void);

/** @brief Start the connection task. Needs lwIP (esp_netif_init()) and PSA crypto (clu_crypto_init()). */
void clu_satel_start(void);

#ifdef __cplusplus
}
#endif
