/**
 * @file satel_proto.h
 * @brief Satel INTEGRA integration protocol (ETHM-1 / ETHM-1 Plus over TCP): frames, checksum,
 *        user codes and the encrypted PDU of ETHM-1 Plus. Pure C, no I/O.
 *
 * Frame: FE FE, payload (command + data), checksum (big endian), FE 0D; every FE inside is sent as
 * FE F0. Encrypted PDU (ETHM-1 Plus): one length byte, then AES-192 encrypted
 * [random 2][counter 2, big endian][id_s][id_r] + frame (padded with FE to at least 16 bytes).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @name Commands used by the GATE ALARM objects
 * @{ */
#define SATEL_CMD_ZONES_VIOLATION        0x00 /**< Inputs (zones) violated: bitmap of 256. */
#define SATEL_CMD_PARTITIONS_REALLY_ARMED 0x0A /**< Partitions armed: bitmap of 32. */
#define SATEL_CMD_OUTPUTS_STATE          0x17 /**< Outputs on: bitmap of 256. */
#define SATEL_CMD_DISARM                 0x84 /**< Disarm partitions: code + bitmap of 32. */
#define SATEL_CMD_OUTPUTS_ON             0x88 /**< Switch outputs on: code + bitmap of 256. */
#define SATEL_CMD_OUTPUTS_OFF            0x89 /**< Switch outputs off: code + bitmap of 256. */
#define SATEL_CMD_FORCE_ARM              0xA0 /**< Force arm partitions in mode 0: code + bitmap of 32. */
#define SATEL_CMD_RESULT                 0xEF /**< Reply: command result (0 ok, 0xFF accepted, else error). */
/** @} */

#define SATEL_PAYLOAD_MAX 64  /**< Largest payload (command + data) handled, without the checksum. */
#define SATEL_CODE_LENGTH 8   /**< User code bytes: up to 16 hex digits, padded with F. */
#define SATEL_KEY_LENGTH  12  /**< Integration key characters (padded with spaces). */
#define SATEL_PDU_HEADER  6   /**< Encrypted PDU header: random 2, counter 2, id_s, id_r. */
#define SATEL_PDU_MAX     255 /**< Largest encrypted PDU (its length is one byte). */

/** @brief Satel checksum of @p data (initial value 0x147A). */
uint16_t satel_crc(const uint8_t *data, size_t length);

/**
 * @brief Frame @p payload: FE FE, escaped payload and checksum, FE 0D.
 * @return Frame length, 0 if it does not fit @p capacity.
 */
size_t satel_frame_encode(const uint8_t *payload, size_t length, uint8_t *out, size_t capacity);

/** @brief Receiving side of the framing, fed byte by byte. Zero it before the first byte. */
typedef struct {
    uint8_t payload[SATEL_PAYLOAD_MAX + 2]; /**< Payload, then the checksum while receiving. */
    size_t length;                          /**< Bytes in @ref payload. */
    uint8_t state;                          /**< Internal. */
} satel_decoder_t;

/**
 * @brief Feed one received byte.
 * @return Payload length (> 0) when a frame with a valid checksum ended: the payload (without the
 *         checksum) is in decoder->payload until the next call; 0 while no frame is complete;
 *         -1 when a frame was dropped (bad checksum, too long, bad escape).
 */
int satel_decoder_push(satel_decoder_t *decoder, uint8_t byte);

/**
 * @brief User code from its text: at most 16 hex digits, padded with F ("1234" -> 12 34 FF FF ...).
 * @return false if @p text is longer than 16 characters or not hex.
 */
bool satel_code_parse(const char *text, uint8_t code[SATEL_CODE_LENGTH]);

/**
 * @brief AES block function for the PDU cipher: one 16-byte block, ECB.
 * @param context  Caller's key handle.
 * @param decrypt  false: encrypt, true: decrypt.
 */
typedef void (*satel_block_fn)(void *context, bool decrypt, const uint8_t input[16], uint8_t output[16]);

/** @brief 24-byte AES-192 key from the integration key: its first 12 characters, space padded, twice. */
void satel_key_derive(const char *integration_key, uint8_t key[24]);

/**
 * @brief Encrypt @p data in place (length >= 16): CBC over the full blocks with the IV E(0), the
 *        tail XORed with E(last cipher block).
 */
void satel_pdu_encrypt(satel_block_fn block, void *context, uint8_t *data, size_t length);

/** @brief Decrypt @p data in place: inverse of satel_pdu_encrypt(). */
void satel_pdu_decrypt(satel_block_fn block, void *context, uint8_t *data, size_t length);

/** @brief Sequence fields of an encrypted connection. Zero it at connect. */
typedef struct {
    uint16_t counter; /**< Sent with every PDU, then incremented. */
    uint8_t id_s;     /**< Our id of the last PDU sent (random); the panel echoes it as its id_r. */
    uint8_t id_r;     /**< The panel's id_s of the last PDU received; sent back as our id_r. */
} satel_session_t;

/**
 * @brief Build an encrypted PDU around @p frame: length byte, then the encrypted header + frame.
 * @param random Three random bytes: two for the header, one for id_s.
 * @return Bytes written to @p out, 0 if it does not fit.
 */
size_t satel_pdu_wrap(satel_session_t *session, const uint8_t random[3], const uint8_t *frame, size_t frame_length,
                      satel_block_fn block, void *context, uint8_t *out, size_t capacity);

/**
 * @brief Decrypt a received PDU (without its length byte) in place and check it answers ours.
 * @return Offset of the frame in @p pdu (::SATEL_PDU_HEADER), -1 if too short or the panel's id_r
 *         is not our last id_s.
 */
int satel_pdu_unwrap(satel_session_t *session, uint8_t *pdu, size_t length, satel_block_fn block, void *context);

#ifdef __cplusplus
}
#endif
