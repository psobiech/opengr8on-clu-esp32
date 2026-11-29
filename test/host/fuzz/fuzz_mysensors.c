/**
 * @file fuzz_mysensors.c
 * @brief libFuzzer harness: MySensors serial lines, binary MyMessage and the RS485 frame receiver
 * (bytes from the gateway / the bus).
 */
#include "fuzz_check.h"
#include "ms_proto.h"
#include "ms_rs485.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void parse_line(const uint8_t *data, size_t size);
static void decode_binary(const uint8_t *data, size_t size);
static void receive_rs485(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    parse_line(data, size);
    decode_binary(data, size);
    receive_rs485(data, size);
    return 0;
}

/** @brief A parsed line formats back to a line that parses to the same message. */
static void parse_line(const uint8_t *data, size_t size)
{
    char *line = malloc(size + 1);
    memcpy(line, data, size);
    line[size] = 0;
    ms_msg_t message;
    if (ms_parse(line, &message)) {
        FUZZ_REQUIRE(message.cmd <= MS_C_STREAM && message.ack <= 1);
        FUZZ_REQUIRE(strlen(message.payload) < MS_PAYLOAD_CAP && !strpbrk(message.payload, "\r\n"));
        char formatted[MS_LINE_CAP];
        int formatted_length = ms_format(&message, formatted, sizeof formatted);
        FUZZ_REQUIRE(formatted_length > 0 && formatted[formatted_length - 1] == '\n');
        ms_msg_t reparsed;
        FUZZ_REQUIRE(ms_parse(formatted, &reparsed));
        FUZZ_REQUIRE(reparsed.node == message.node && reparsed.child == message.child &&
                     reparsed.cmd == message.cmd && reparsed.ack == message.ack && reparsed.type == message.type &&
                     strcmp(reparsed.payload, message.payload) == 0);
    }
    free(line);
}

/** @brief A decoded MyMessage is one serial-safe line that the gateway can re-encode. */
static void decode_binary(const uint8_t *data, size_t size)
{
    ms_bin_t decoded;
    if (!ms_bin_decode(data, size, &decoded)) {
        return;
    }
    FUZZ_REQUIRE(decoded.message.cmd <= MS_C_STREAM);
    FUZZ_REQUIRE(memchr(decoded.message.payload, 0, sizeof decoded.message.payload) != NULL);
    FUZZ_REQUIRE(!strpbrk(decoded.message.payload, "\r\n"));
    uint8_t encoded[MS_RS485_MAX_DATA];
    size_t encoded_length = ms_bin_encode(&decoded.message, decoded.destination, encoded, sizeof encoded);
    FUZZ_REQUIRE(encoded_length <= sizeof encoded);
}

/** @brief Frames out of the receiver are for the gateway (or broadcast), not from it, within the limit. */
static void receive_rs485(const uint8_t *data, size_t size)
{
    ms_rs485_rx_t parser;
    ms_rs485_rx_init(&parser, MS_GATEWAY);
    for (size_t i = 0; i < size; i++) {
        ms_rs485_frame_t frame;
        int result = ms_rs485_rx_push(&parser, data[i], &frame);
        FUZZ_REQUIRE(result >= -1 && result <= 1);
        if (result == 1) {
            FUZZ_REQUIRE(frame.len < MS_RS485_MAX_DATA);
            FUZZ_REQUIRE(frame.to == MS_GATEWAY || frame.to == MS_BROADCAST);
            FUZZ_REQUIRE(frame.from != MS_GATEWAY);
        }
    }
}
