/**
 * @file satel_proto.c
 * @brief Satel INTEGRA integration protocol: frames, checksum, user codes, ETHM-1 Plus PDU cipher.
 */
#include "satel_proto.h"

#include <string.h>

#define FRAME_MARK   0xFE
#define FRAME_ESCAPE 0xF0
#define FRAME_END    0x0D
#define BLOCK        16

enum { WAIT_START, WAIT_SECOND_START, IN_FRAME, IN_FRAME_MARK };

static size_t put_escaped(uint8_t *out, size_t position, size_t capacity, uint8_t byte);
static void xor_block(uint8_t *target, const uint8_t *mask, size_t length);
static int hex_digit(char character);

uint16_t satel_crc(const uint8_t *data, size_t length)
{
    uint16_t crc = 0x147A;
    for (size_t i = 0; i < length; i++) {
        crc = (uint16_t)((crc << 1) | (crc >> 15));
        crc ^= 0xFFFF;
        crc = (uint16_t)(crc + (crc >> 8) + data[i]);
    }
    return crc;
}

size_t satel_frame_encode(const uint8_t *payload, size_t length, uint8_t *out, size_t capacity)
{
    if (capacity < 2) {
        return 0;
    }
    out[0] = FRAME_MARK;
    out[1] = FRAME_MARK;
    size_t position = 2;
    uint16_t crc = satel_crc(payload, length);
    for (size_t i = 0; i < length && position; i++) {
        position = put_escaped(out, position, capacity, payload[i]);
    }
    if (position) {
        position = put_escaped(out, position, capacity, (uint8_t)(crc >> 8));
    }
    if (position) {
        position = put_escaped(out, position, capacity, (uint8_t)crc);
    }
    if (!position || position + 2 > capacity) {
        return 0;
    }
    out[position++] = FRAME_MARK;
    out[position++] = FRAME_END;
    return position;
}

int satel_decoder_push(satel_decoder_t *decoder, uint8_t byte)
{
    switch (decoder->state) {
    case WAIT_START:
        if (byte == FRAME_MARK) {
            decoder->state = WAIT_SECOND_START;
        }
        return 0;
    case WAIT_SECOND_START:
        decoder->state = byte == FRAME_MARK ? IN_FRAME : WAIT_START;
        decoder->length = 0;
        return 0;
    case IN_FRAME:
        if (byte == FRAME_MARK) {
            decoder->state = IN_FRAME_MARK;
            return 0;
        }
        break;
    default: // IN_FRAME_MARK
        if (byte == FRAME_MARK) { // FE FE again: a new frame starts
            decoder->state = IN_FRAME;
            decoder->length = 0;
            return 0;
        }
        if (byte == FRAME_END) {
            decoder->state = WAIT_START;
            size_t total = decoder->length;
            if (total < 3) { // command + checksum at least
                return -1;
            }
            uint16_t received = (uint16_t)(decoder->payload[total - 2] << 8 | decoder->payload[total - 1]);
            return satel_crc(decoder->payload, total - 2) == received ? (int)(total - 2) : -1;
        }
        if (byte != FRAME_ESCAPE) {
            decoder->state = WAIT_START;
            return -1;
        }
        decoder->state = IN_FRAME;
        byte = FRAME_MARK;
        break;
    }
    if (decoder->length >= sizeof decoder->payload) {
        decoder->state = WAIT_START;
        return -1;
    }
    decoder->payload[decoder->length++] = byte;
    return 0;
}

bool satel_code_parse(const char *text, uint8_t code[SATEL_CODE_LENGTH])
{
    size_t text_length = strlen(text);
    if (text_length > SATEL_CODE_LENGTH * 2) {
        return false;
    }
    for (size_t i = 0; i < SATEL_CODE_LENGTH * 2; i++) {
        int digit = i < text_length ? hex_digit(text[i]) : 0xF;
        if (digit < 0) {
            return false;
        }
        if (i % 2 == 0) {
            code[i / 2] = (uint8_t)(digit << 4);
        } else {
            code[i / 2] |= (uint8_t)digit;
        }
    }
    return true;
}

void satel_key_derive(const char *integration_key, uint8_t key[24])
{
    size_t key_length = strlen(integration_key);
    for (size_t i = 0; i < SATEL_KEY_LENGTH; i++) {
        key[i] = key[i + SATEL_KEY_LENGTH] = i < key_length ? (uint8_t)integration_key[i] : ' ';
    }
}

void satel_pdu_encrypt(satel_block_fn block, void *context, uint8_t *data, size_t length)
{
    static const uint8_t ZERO[BLOCK];
    uint8_t chain[BLOCK];
    block(context, false, ZERO, chain);
    size_t offset = 0;
    for (; offset + BLOCK <= length; offset += BLOCK) {
        xor_block(data + offset, chain, BLOCK);
        block(context, false, data + offset, data + offset);
        memcpy(chain, data + offset, BLOCK);
    }
    if (offset < length) {
        uint8_t mask[BLOCK];
        block(context, false, chain, mask);
        xor_block(data + offset, mask, length - offset);
    }
}

void satel_pdu_decrypt(satel_block_fn block, void *context, uint8_t *data, size_t length)
{
    static const uint8_t ZERO[BLOCK];
    uint8_t chain[BLOCK];
    block(context, false, ZERO, chain);
    size_t offset = 0;
    for (; offset + BLOCK <= length; offset += BLOCK) {
        uint8_t cipher_block[BLOCK];
        memcpy(cipher_block, data + offset, BLOCK);
        block(context, true, cipher_block, data + offset);
        xor_block(data + offset, chain, BLOCK);
        memcpy(chain, cipher_block, BLOCK);
    }
    if (offset < length) {
        uint8_t mask[BLOCK];
        block(context, false, chain, mask);
        xor_block(data + offset, mask, length - offset);
    }
}

size_t satel_pdu_wrap(satel_session_t *session, const uint8_t random[3], const uint8_t *frame, size_t frame_length,
                      satel_block_fn block, void *context, uint8_t *out, size_t capacity)
{
    size_t pdu_length = SATEL_PDU_HEADER + frame_length;
    if (pdu_length < BLOCK) {
        pdu_length = BLOCK;
    }
    if (pdu_length > SATEL_PDU_MAX || pdu_length + 1 > capacity) {
        return 0;
    }
    uint8_t *pdu = out + 1;
    out[0] = (uint8_t)pdu_length;
    pdu[0] = random[0];
    pdu[1] = random[1];
    pdu[2] = (uint8_t)(session->counter >> 8);
    pdu[3] = (uint8_t)session->counter;
    pdu[4] = random[2];
    pdu[5] = session->id_r;
    memcpy(pdu + SATEL_PDU_HEADER, frame, frame_length);
    memset(pdu + SATEL_PDU_HEADER + frame_length, FRAME_MARK, pdu_length - SATEL_PDU_HEADER - frame_length);
    session->counter++;
    session->id_s = random[2];
    satel_pdu_encrypt(block, context, pdu, pdu_length);
    return pdu_length + 1;
}

int satel_pdu_unwrap(satel_session_t *session, uint8_t *pdu, size_t length, satel_block_fn block, void *context)
{
    if (length < SATEL_PDU_HEADER) {
        return -1;
    }
    satel_pdu_decrypt(block, context, pdu, length);
    // The panel's counter is not checked; its id_r must be the id_s of our last PDU.
    if (pdu[5] != session->id_s) {
        return -1;
    }
    session->id_r = pdu[4];
    return SATEL_PDU_HEADER;
}

/** @brief Append @p byte (FE escaped as FE F0). @return New position, 0 if it does not fit. */
static size_t put_escaped(uint8_t *out, size_t position, size_t capacity, uint8_t byte)
{
    size_t needed = byte == FRAME_MARK ? 2 : 1;
    if (position + needed > capacity) {
        return 0;
    }
    out[position++] = byte;
    if (byte == FRAME_MARK) {
        out[position++] = FRAME_ESCAPE;
    }
    return position;
}

static void xor_block(uint8_t *target, const uint8_t *mask, size_t length)
{
    for (size_t i = 0; i < length; i++) {
        target[i] ^= mask[i];
    }
}

static int hex_digit(char character)
{
    if (character >= '0' && character <= '9') {
        return character - '0';
    }
    if (character >= 'a' && character <= 'f') {
        return character - 'a' + 10;
    }
    if (character >= 'A' && character <= 'F') {
        return character - 'A' + 10;
    }
    return -1;
}
