/**
 * @file test_proto_props.c
 * @brief Round-trip and invariant tests of the clu_proto codecs over generated inputs.
 *
 * Every case is generated from a fixed seed, so a run is repeatable: encode then decode gives the
 * input back, streams split at random points and mixed with noise give the same frames, and the
 * parsers of untrusted input keep their output invariants. test_proto.c holds the example vectors.
 */
#include "clu_keys.h"
#include "ms_proto.h"
#include "ms_rs485.h"
#include "tfbus_frame.h"
#include "tftp_proto.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/** @brief Generated cases per property. */
#define ROUNDS 2000

static int failures;
static uint64_t s_random_state = 0x9e3779b97f4a7c15u;

static void check(const char *name, int cond);
static uint32_t random_below(uint32_t limit);
static uint8_t random_byte(void);
static uint8_t random_byte_except(uint8_t excluded);

static void test_pkcs7(void);
static void test_tfbus_stream(void);
static void test_tfbus_tlv(void);
static void test_ms_serial(void);
static void test_ms_binary(void);
static void test_ms_rs485_stream(void);
static void test_netascii(void);
static void test_tftp_paths(void);
static void test_tftp_requests(void);

int main(void)
{
    test_pkcs7();
    test_tfbus_stream();
    test_tfbus_tlv();
    test_ms_serial();
    test_ms_binary();
    test_ms_rs485_stream();
    test_netascii();
    test_tftp_paths();
    test_tftp_requests();

    printf("\n%s (%d failures)\n", failures ? "FAILED" : "PASSED", failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}

/** @brief Print a named result. */
static void check(const char *name, int cond)
{
    printf("%s %s\n", cond ? "ok  " : "FAIL", name);
    failures += !cond;
}

// ---------------------------------------------------------------- PKCS#7

static void test_pkcs7(void)
{
    bool round_trip_ok = true;
    bool corruption_rejected = true;
    for (size_t data_length = 0; data_length <= 64; data_length++) {
        uint8_t padded[96];
        for (size_t i = 0; i < data_length; i++) {
            padded[i] = random_byte();
        }
        size_t padded_length = clu_pkcs7_pad(padded, data_length);
        round_trip_ok &= padded_length % 16 == 0 && padded_length > data_length && padded_length <= data_length + 16 &&
                         clu_pkcs7_unpad(padded, padded_length) == (int)data_length;
        for (size_t corrupted = data_length; corrupted < padded_length; corrupted++) {
            uint8_t original = padded[corrupted];
            padded[corrupted] = (uint8_t)(original + 1 + random_below(255));
            int unpadded_length = clu_pkcs7_unpad(padded, padded_length);
            // the last byte may become another valid padding length; any other change is caught
            corruption_rejected &= unpadded_length == -1 || (corrupted == padded_length - 1 && unpadded_length >= 0);
            padded[corrupted] = original;
        }
    }
    check("pkcs7: pad then unpad gives the length back for 0..64 bytes", round_trip_ok);
    check("pkcs7: a changed padding byte is rejected", corruption_rejected);

    bool random_blocks_consistent = true;
    for (int round = 0; round < ROUNDS; round++) {
        uint8_t block[48];
        size_t block_length = random_below(sizeof block + 1);
        for (size_t i = 0; i < block_length; i++) {
            block[i] = random_byte();
        }
        if (block_length && random_below(2) == 0) { // a uniform tail now and then, 0 and 17 included
            uint8_t padding_length = (uint8_t)random_below(18);
            for (size_t i = 0; i < padding_length && i < block_length; i++) {
                block[block_length - 1 - i] = padding_length;
            }
        }
        int unpadded_length = clu_pkcs7_unpad(block, block_length);
        if (unpadded_length >= 0) {
            size_t padding_length = block_length - (size_t)unpadded_length;
            random_blocks_consistent &= block_length % 16 == 0 && padding_length >= 1 && padding_length <= 16 &&
                                        block[block_length - 1] == padding_length;
            for (size_t i = (size_t)unpadded_length; i < block_length; i++) {
                random_blocks_consistent &= block[i] == padding_length;
            }
        }
    }
    check("pkcs7: unpad of random blocks accepts only whole-block, uniform padding", random_blocks_consistent);
}

// ---------------------------------------------------------------- TF-Bus frames

/** @brief Frames sent into the stream and frames the parser delivered. */
typedef struct {
    uint8_t frames[64][TFBUS_MAX_FRAME];
    size_t frame_lengths[64];
    size_t frame_count;
    size_t delivered_count;
    bool delivered_match;
} tfbus_stream_t;

static size_t random_tfbus_frame(uint8_t *frame);
static void on_stream_frame(const uint8_t *frame, size_t frame_length, void *ctx);

static void test_tfbus_stream(void)
{
    bool all_delivered = true;
    bool responses_parse = true;
    static uint8_t stream[64 * (TFBUS_MAX_FRAME + 8)];
    for (int round = 0; round < ROUNDS / 4; round++) {
        tfbus_stream_t sent = {.delivered_match = true};
        size_t stream_length = 0;
        sent.frame_count = 1 + random_below(64);
        for (size_t i = 0; i < sent.frame_count; i++) {
            size_t noise_length = random_below(4) == 0 ? random_below(8) : 0;
            for (size_t j = 0; j < noise_length; j++) {
                stream[stream_length++] = random_byte_except(TFBUS_START); // noise never starts a frame
            }
            sent.frame_lengths[i] = random_tfbus_frame(sent.frames[i]);
            memcpy(stream + stream_length, sent.frames[i], sent.frame_lengths[i]);
            stream_length += sent.frame_lengths[i];

            const uint8_t *payload;
            size_t payload_length;
            if (sent.frames[i][1] == TFBUS_CLU_ADDR) {
                responses_parse &= tfbus_parse_response(sent.frames[i], sent.frame_lengths[i], &payload, &payload_length) &&
                                   payload == sent.frames[i] + 3 && payload_length == sent.frame_lengths[i] - 4;
            }
        }
        tfbus_rx_t parser;
        tfbus_rx_init(&parser);
        for (size_t offset = 0; offset < stream_length;) {
            size_t chunk_length = 1 + random_below(40);
            if (chunk_length > stream_length - offset) {
                chunk_length = stream_length - offset;
            }
            tfbus_rx_push(&parser, stream + offset, chunk_length, on_stream_frame, &sent);
            offset += chunk_length;
        }
        all_delivered &= sent.delivered_match && sent.delivered_count == sent.frame_count;
    }
    check("tfbus rx: frames in noise, split at random points -> the same frames, in order", all_delivered);
    check("tfbus rx: module replies parse back to their payload", responses_parse);
}

/** @brief One random valid frame: a module reply or a CLU -> module frame with a fixed or record length. */
static size_t random_tfbus_frame(uint8_t *frame)
{
    uint8_t payload[TFBUS_MAX_PAYLOAD];
    uint8_t module_address = (uint8_t)(TFBUS_MIN_ADDR + random_below(TFBUS_MAX_ADDR));
    switch (random_below(6)) {
    case 0: {
        size_t payload_length = random_below(TFBUS_MAX_PAYLOAD + 1);
        for (size_t i = 0; i < payload_length; i++) {
            payload[i] = random_byte();
        }
        frame[0] = TFBUS_START;
        frame[1] = TFBUS_CLU_ADDR;
        frame[2] = (uint8_t)(payload_length + 1);
        memcpy(frame + 3, payload, payload_length);
        frame[3 + payload_length] = tfbus_xor(frame, 3 + payload_length);
        return payload_length + 4;
    }
    case 1:
        return tfbus_status_poll(frame, TFBUS_MAX_FRAME, module_address);
    case 2:
        return tfbus_addr_assign(frame, TFBUS_MAX_FRAME, (uint32_t)random_below(UINT32_MAX), module_address);
    case 3:
        return tfbus_addr_confirm(frame, TFBUS_MAX_FRAME, module_address);
    case 4: {
        size_t data_length = random_below(22);
        for (size_t i = 0; i < data_length; i++) {
            payload[i] = random_byte();
        }
        return tfbus_cmd(frame, TFBUS_MAX_FRAME, module_address, random_byte(), payload, data_length);
    }
    default: {
        uint8_t record_data[TFBUS_MAX_PAYLOAD];
        for (size_t i = 0; i < sizeof record_data; i++) {
            record_data[i] = random_byte();
        }
        tfbus_tlv_t record = {.type = random_byte(), .meta = random_byte(), .len = (uint8_t)random_below(24),
                              .data = record_data};
        return tfbus_module_cmd(frame, TFBUS_MAX_FRAME, module_address, &record, 1);
    }
    }
}

static void on_stream_frame(const uint8_t *frame, size_t frame_length, void *ctx)
{
    tfbus_stream_t *sent = ctx;
    size_t index = sent->delivered_count++;
    sent->delivered_match &= index < sent->frame_count && frame_length == sent->frame_lengths[index] &&
                             memcmp(frame, sent->frames[index], frame_length) == 0;
}

static void test_tfbus_tlv(void)
{
    bool round_trip_ok = true;
    bool capped_by_max = true;
    for (int round = 0; round < ROUNDS; round++) {
        uint8_t record_data[TFBUS_MAX_PAYLOAD];
        for (size_t i = 0; i < sizeof record_data; i++) {
            record_data[i] = random_byte();
        }
        tfbus_tlv_t records[8];
        size_t record_count = 1 + random_below(8);
        size_t used = 2;
        for (size_t i = 0; i < record_count; i++) {
            size_t room = TFBUS_MAX_PAYLOAD - used - 3;
            uint8_t record_length = (uint8_t)random_below((uint32_t)(room < 6 ? room : 6) + 1);
            records[i] = (tfbus_tlv_t){.type = random_byte(), .meta = random_byte(), .len = record_length,
                                       .data = record_data + random_below(sizeof record_data - record_length + 1)};
            used += 3 + record_length;
            if (used + 3 > TFBUS_MAX_PAYLOAD) {
                record_count = i + 1;
                break;
            }
        }
        uint8_t frame[TFBUS_MAX_FRAME];
        size_t frame_length = tfbus_module_cmd(frame, sizeof frame, 7, records, record_count);
        // MODULE_CMD payload: length (itself included), then the STATUS_POLL record list
        tfbus_tlv_t parsed[8];
        const uint8_t *record_list = frame + 4;
        size_t record_list_length = frame[3] - 1u;
        int parsed_count = tfbus_parse_tlv(record_list, record_list_length, parsed, 8);
        bool same = frame_length == 4 + (size_t)frame[3] && parsed_count == (int)record_count;
        for (int i = 0; same && i < parsed_count; i++) {
            same = parsed[i].type == records[i].type && parsed[i].meta == records[i].meta &&
                   parsed[i].len == records[i].len && memcmp(parsed[i].data, records[i].data, records[i].len) == 0;
        }
        round_trip_ok &= same;
        if (record_count > 1) {
            capped_by_max &= tfbus_parse_tlv(record_list, record_list_length, parsed, 1) == 1;
        }
    }
    check("tfbus tlv: module_cmd records parse back unchanged", round_trip_ok);
    check("tfbus tlv: more records than max -> max returned", capped_by_max);

    bool random_payloads_bounded = true;
    for (int round = 0; round < ROUNDS; round++) {
        uint8_t payload[TFBUS_MAX_PAYLOAD];
        size_t payload_length = random_below(sizeof payload + 1);
        for (size_t i = 0; i < payload_length; i++) {
            payload[i] = random_below(3) ? (uint8_t)random_below(6) : random_byte(); // short lengths parse more often
        }
        tfbus_tlv_t parsed[4];
        int parsed_count = tfbus_parse_tlv(payload, payload_length, parsed, 4);
        if (parsed_count < -1 || parsed_count > 4) {
            random_payloads_bounded = false;
        }
        for (int i = 0; i < parsed_count; i++) {
            random_payloads_bounded &= parsed[i].data >= payload + 4 &&
                                       parsed[i].data + parsed[i].len <= payload + payload_length;
        }
    }
    check("tfbus tlv: random payloads -> -1 or records inside the payload", random_payloads_bounded);
}

// ---------------------------------------------------------------- MySensors

static void random_text(char *out, size_t max_length);
static bool same_message(const ms_msg_t *left, const ms_msg_t *right);

static void test_ms_serial(void)
{
    bool round_trip_ok = true;
    for (int round = 0; round < ROUNDS; round++) {
        ms_msg_t message = {.node = random_byte(), .child = random_byte(), .cmd = (uint8_t)random_below(5),
                            .ack = (uint8_t)random_below(2), .type = random_byte()};
        random_text(message.payload, MS_PAYLOAD_CAP - 1);
        char line[MS_LINE_CAP];
        int line_length = ms_format(&message, line, sizeof line);
        ms_msg_t parsed;
        round_trip_ok &= line_length > 0 && line[line_length - 1] == '\n' && ms_parse(line, &parsed) &&
                         same_message(&parsed, &message);
    }
    check("mysensors serial: format then parse gives the message back", round_trip_ok);
}

static void test_ms_binary(void)
{
    bool text_round_trip = true;
    bool stream_round_trip = true;
    bool random_decode_line_safe = true;
    for (int round = 0; round < ROUNDS; round++) {
        ms_msg_t message = {.node = random_byte(), .child = random_byte(), .cmd = (uint8_t)random_below(MS_C_STREAM),
                            .ack = (uint8_t)random_below(2), .type = random_byte()};
        random_text(message.payload, 25);
        uint8_t sender = random_byte();
        uint8_t encoded[MS_RS485_MAX_DATA];
        size_t encoded_length = ms_bin_encode(&message, sender, encoded, sizeof encoded);
        ms_bin_t decoded;
        bool empty = !message.payload[0];
        text_round_trip &= encoded_length >= MS_BIN_HEADER && ms_bin_decode(encoded, encoded_length, &decoded) &&
                           decoded.sender == sender && decoded.last == sender && decoded.destination == message.node &&
                           decoded.message.node == sender && decoded.message.child == message.child &&
                           decoded.message.cmd == message.cmd && decoded.message.type == message.type &&
                           decoded.req_echo == message.ack && !decoded.is_echo &&
                           decoded.ptype == (empty ? MS_P_BYTE : MS_P_STRING) &&
                           strcmp(decoded.message.payload, empty ? "0" : message.payload) == 0;

        // C_STREAM: upper-case hex in, P_CUSTOM bytes on the wire, the same hex out
        ms_msg_t stream_message = message;
        stream_message.cmd = MS_C_STREAM;
        size_t byte_count = 1 + random_below(25);
        for (size_t i = 0; i < byte_count; i++) {
            snprintf(stream_message.payload + 2 * i, 3, "%02X", random_byte());
        }
        encoded_length = ms_bin_encode(&stream_message, sender, encoded, sizeof encoded);
        stream_round_trip &= encoded_length == MS_BIN_HEADER + byte_count &&
                             ms_bin_decode(encoded, encoded_length, &decoded) && decoded.ptype == MS_P_CUSTOM &&
                             decoded.message.cmd == MS_C_STREAM &&
                             strcmp(decoded.message.payload, stream_message.payload) == 0;

        // any bytes: the decoded payload is a terminated text line for the serial side
        uint8_t random_message[MS_BIN_HEADER + 32];
        size_t random_length = random_below(sizeof random_message + 1);
        for (size_t i = 0; i < random_length; i++) {
            random_message[i] = random_below(4) == 0 ? (uint8_t)(random_below(2) ? '\n' : '\r') : random_byte();
        }
        if (random_length > 3) {
            random_message[3] = (uint8_t)((random_message[3] & ~0x03) | 2); // protocol version 2
        }
        if (ms_bin_decode(random_message, random_length, &decoded)) {
            size_t payload_length = strnlen(decoded.message.payload, sizeof decoded.message.payload);
            random_decode_line_safe &= payload_length < sizeof decoded.message.payload &&
                                       !strpbrk(decoded.message.payload, "\r\n") && decoded.message.cmd <= MS_C_STREAM;
        }
    }
    check("mysensors binary: text / empty payload encode then decode gives the message back", text_round_trip);
    check("mysensors binary: random messages decode to one terminated line", random_decode_line_safe);
    check("mysensors binary: C_STREAM hex encode then decode gives the same hex", stream_round_trip);
}

/** @brief Frames for the gateway (address 0) and for others, in noise, fed one byte at a time. */
static void test_ms_rs485_stream(void)
{
    bool only_ours_delivered = true;
    for (int round = 0; round < ROUNDS / 4; round++) {
        ms_rs485_rx_t parser;
        ms_rs485_rx_init(&parser, MS_GATEWAY);
        size_t expected = 0;
        size_t delivered = 0;
        for (int frame_index = 0; frame_index < 16; frame_index++) {
            uint8_t noise_length = (uint8_t)(random_below(3) == 0 ? random_below(8) : 0);
            for (uint8_t i = 0; i < noise_length; i++) {
                ms_rs485_frame_t unused;
                only_ours_delivered &= ms_rs485_rx_push(&parser, random_byte_except(0x01), &unused) == 0;
            }
            // ours: to the gateway or broadcast, from a node; others: to another node or from the gateway
            bool ours = random_below(3) != 0;
            uint8_t from = (uint8_t)(1 + random_below(254));
            uint8_t to = random_below(2) ? MS_GATEWAY : MS_BROADCAST;
            if (!ours) {
                if (random_below(2)) {
                    to = (uint8_t)(1 + random_below(254));
                    from = to == 254 ? 1 : (uint8_t)(to + 1);
                } else {
                    from = MS_GATEWAY;
                }
            }
            uint8_t data[MS_RS485_MAX_DATA - 1];
            size_t data_length = random_below(sizeof data + 1);
            uint8_t frame[MS_RS485_MAX_FRAME];
            size_t frame_length;
            do { // a skipped frame's bytes go through the header window: keep SOH out of them
                for (size_t i = 0; i < data_length; i++) {
                    data[i] = ours ? random_byte() : random_byte_except(0x01);
                }
                frame_length = ms_rs485_encode(to, from, data, data_length, frame, sizeof frame);
            } while (!ours && frame[frame_length - 2] == 0x01); // nor in its checksum
            expected += ours;
            for (size_t i = 0; i < frame_length; i++) {
                ms_rs485_frame_t received;
                int result = ms_rs485_rx_push(&parser, frame[i], &received);
                if (result == 1) {
                    delivered++;
                    only_ours_delivered &= ours && i == frame_length - 1 && received.to == to &&
                                           received.from == from && received.len == data_length &&
                                           memcmp(received.data, data, data_length) == 0;
                } else {
                    only_ours_delivered &= result == 0;
                }
            }
        }
        only_ours_delivered &= delivered == expected;
    }
    check("mysensors rs485: frames in noise -> ours delivered intact, others skipped", only_ours_delivered);

    uint8_t data[MS_RS485_MAX_DATA + 1] = {0};
    uint8_t frame[MS_RS485_MAX_FRAME + 8];
    check("mysensors rs485: encode rejects data over MS_RS485_MAX_DATA",
          ms_rs485_encode(0, 1, data, MS_RS485_MAX_DATA + 1, frame, sizeof frame) == 0);
    check("mysensors rs485: encode rejects a too small buffer", ms_rs485_encode(0, 1, data, 4, frame, 12) == 0 &&
                                                                    ms_rs485_encode(0, 1, data, 4, frame, 13) == 13);
}

/** @brief Random printable text (no line breaks), 0..max_length characters, NUL-terminated. */
static void random_text(char *out, size_t max_length)
{
    size_t text_length = random_below((uint32_t)max_length + 1);
    for (size_t i = 0; i < text_length; i++) {
        out[i] = (char)(0x20 + random_below(0x7f - 0x20));
    }
    out[text_length] = 0;
}

static bool same_message(const ms_msg_t *left, const ms_msg_t *right)
{
    return left->node == right->node && left->child == right->child && left->cmd == right->cmd &&
           left->ack == right->ack && left->type == right->type && strcmp(left->payload, right->payload) == 0;
}

// ---------------------------------------------------------------- TFTP

static size_t netascii_encode(const uint8_t *in, size_t length, uint8_t *out);

static void test_netascii(void)
{
    bool round_trip_ok = true;
    bool output_bounded = true;
    for (int round = 0; round < ROUNDS; round++) {
        uint8_t original[256];
        size_t original_length = random_below(sizeof original + 1);
        for (size_t i = 0; i < original_length; i++) {
            uint32_t pick = random_below(6); // line ends and NULs often, to hit every rule
            original[i] = pick == 0 ? '\r' : pick == 1 ? '\n' : pick == 2 ? 0 : random_byte();
        }
        uint8_t encoded[2 * sizeof original];
        size_t encoded_length = netascii_encode(original, original_length, encoded);
        bool random_wire = random_below(4) == 0; // also raw bytes that are not valid netascii
        if (random_wire) {
            for (size_t i = 0; i < encoded_length; i++) {
                encoded[i] = random_below(3) == 0 ? '\r' : random_byte();
            }
        }

        uint8_t decoded[2 * sizeof original + 1];
        size_t decoded_length = 0;
        bool pending_cr = false;
        for (size_t offset = 0; offset < encoded_length;) {
            size_t chunk_length = 1 + random_below(16);
            if (chunk_length > encoded_length - offset) {
                chunk_length = encoded_length - offset;
            }
            // exactly the documented room (len + 1), on the heap: AddressSanitizer catches more
            uint8_t *chunk_out = malloc(chunk_length + 1);
            size_t chunk_out_length = tftp_netascii_decode(encoded + offset, chunk_length, chunk_out, &pending_cr);
            output_bounded &= chunk_out_length <= chunk_length + 1;
            memcpy(decoded + decoded_length, chunk_out, chunk_out_length);
            decoded_length += chunk_out_length;
            free(chunk_out);
            offset += chunk_length;
        }
        if (pending_cr) {
            decoded[decoded_length++] = '\r'; // clu_tftp writes a CR still pending at the end
        }
        if (!random_wire) {
            round_trip_ok &= decoded_length == original_length && memcmp(decoded, original, original_length) == 0;
        }
    }
    check("netascii: encode, split at random points, decode gives the bytes back", round_trip_ok);
    check("netascii: a chunk decodes to at most its length + 1", output_bounded);
}

/** @brief Netascii encode (LF -> CR LF, CR -> CR NUL), as clu_tftp sends files. */
static size_t netascii_encode(const uint8_t *in, size_t length, uint8_t *out)
{
    size_t encoded_length = 0;
    for (size_t i = 0; i < length; i++) {
        if (in[i] == '\n') {
            out[encoded_length++] = '\r';
            out[encoded_length++] = '\n';
        } else if (in[i] == '\r') {
            out[encoded_length++] = '\r';
            out[encoded_length++] = 0;
        } else {
            out[encoded_length++] = in[i];
        }
    }
    return encoded_length;
}

static bool path_stays_in_drive(const char *resolved_path);

/** @brief Names built from separators, dots, drive letters and control characters. */
static void test_tftp_paths(void)
{
    static const char alphabet[] = {'a', 'P', 'z', '.', '.', '/', '\\', ':', 'x', '1', ' ', '\t', '~', '\x7f'};
    bool confined = true;
    size_t accepted_count = 0;
    for (int round = 0; round < ROUNDS * 5; round++) {
        char filename[16];
        size_t filename_length = random_below(sizeof filename);
        for (size_t i = 0; i < filename_length; i++) {
            filename[i] = alphabet[random_below(sizeof alphabet)];
        }
        filename[filename_length] = 0;
        char resolved_path[64];
        if (tftp_resolve_path("/fs", filename, resolved_path, sizeof resolved_path)) {
            accepted_count++;
            confined &= path_stays_in_drive(resolved_path);
        }
    }
    check("tftp paths: every accepted name is one plain file under /fs/<drive>/", confined);
    check("tftp paths: the generator reaches accepted names", accepted_count > 100);
}

/** @brief "/fs/<lower-case letter>/<name>": name without separators, ':' or control characters, not "." / "..". */
static bool path_stays_in_drive(const char *resolved_path)
{
    if (strncmp(resolved_path, "/fs/", 4) != 0 || resolved_path[4] < 'a' || resolved_path[4] > 'z' ||
        resolved_path[5] != '/') {
        return false;
    }
    const char *name = resolved_path + 6;
    if (!name[0] || strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
        return false;
    }
    for (const char *character = name; *character; character++) {
        if (*character == '/' || *character == '\\' || *character == ':' || (unsigned char)*character < 0x20) {
            return false;
        }
    }
    return true;
}

static void test_tftp_requests(void)
{
    bool inside_packet = true;
    for (int round = 0; round < ROUNDS * 5; round++) {
        uint8_t packet[24];
        size_t packet_length = random_below(sizeof packet + 1);
        for (size_t i = 0; i < packet_length; i++) {
            packet[i] = random_below(4) == 0 ? 0 : random_byte(); // NULs often, to get two strings
        }
        uint16_t opcode;
        const char *filename;
        const char *mode;
        if (tftp_parse_request(packet, packet_length, &opcode, &filename, &mode)) {
            const char *packet_end = (const char *)packet + packet_length;
            size_t filename_length = strnlen(filename, (size_t)(packet_end - filename));
            size_t mode_length = strnlen(mode, (size_t)(packet_end - mode));
            inside_packet &= opcode == (packet[0] << 8 | packet[1]) && filename == (const char *)packet + 2 &&
                             filename_length > 0 && filename + filename_length < packet_end &&
                             mode == filename + filename_length + 1 && mode + mode_length < packet_end;
        }
    }
    check("tftp requests: accepted file name and mode are NUL-terminated inside the packet", inside_packet);
}

// ---------------------------------------------------------------- random numbers (xorshift64*)

/** @brief Uniform-enough number in [0, limit); limit 0 gives 0. */
static uint32_t random_below(uint32_t limit)
{
    s_random_state ^= s_random_state >> 12;
    s_random_state ^= s_random_state << 25;
    s_random_state ^= s_random_state >> 27;
    uint32_t value = (uint32_t)((s_random_state * 0x2545f4914f6cdd1du) >> 32);
    return limit ? value % limit : 0;
}

static uint8_t random_byte(void)
{
    return (uint8_t)random_below(256);
}

static uint8_t random_byte_except(uint8_t excluded)
{
    uint8_t value;
    do {
        value = random_byte();
    } while (value == excluded);
    return value;
}
