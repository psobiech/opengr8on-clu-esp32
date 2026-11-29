/**
 * @file fuzz_tfbus.c
 * @brief libFuzzer harness: TF-Bus RX stream parser and payload parsers (bytes from the RS485 bus).
 *
 * The first input byte picks the chunk size the stream is pushed in; the rest is the stream and,
 * as a whole, a response frame / record list / DISCOVER reply / emulated-module command.
 */
#include "fuzz_check.h"
#include "tfbus_frame.h"
#include "tfbus_vmod.h"

#include <stdint.h>
#include <string.h>

static void on_frame(const uint8_t *frame, size_t frame_length, void *ctx);
static void parse_payloads(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size == 0) {
        return 0;
    }
    size_t chunk_size = 1 + data[0] % 64;
    data++;
    size--;

    tfbus_rx_t parser;
    tfbus_rx_init(&parser);
    for (size_t offset = 0; offset < size; offset += chunk_size) {
        size_t chunk_length = size - offset < chunk_size ? size - offset : chunk_size;
        tfbus_rx_push(&parser, data + offset, chunk_length, on_frame, NULL);
        FUZZ_REQUIRE(parser.len < sizeof parser.buf);
    }
    parse_payloads(data, size);
    return 0;
}

/** @brief Every delivered frame is a whole, checksummed frame within the bus limits. */
static void on_frame(const uint8_t *frame, size_t frame_length, void *ctx)
{
    (void)ctx;
    FUZZ_REQUIRE(frame_length >= 4 && frame_length <= TFBUS_MAX_FRAME);
    FUZZ_REQUIRE(frame[0] == TFBUS_START);
    FUZZ_REQUIRE(tfbus_xor(frame, frame_length - 1) == frame[frame_length - 1]);
}

static void parse_payloads(const uint8_t *data, size_t size)
{
    const uint8_t *payload;
    size_t payload_length;
    if (tfbus_parse_response(data, size, &payload, &payload_length)) {
        FUZZ_REQUIRE(payload == data + 3 && payload_length + 4 <= size && payload_length <= TFBUS_MAX_PAYLOAD);
    }

    tfbus_tlv_t records[8];
    int record_count = tfbus_parse_tlv(data, size, records, 8);
    FUZZ_REQUIRE(record_count >= -1 && record_count <= 8);
    for (int i = 0; i < record_count; i++) {
        FUZZ_REQUIRE(records[i].data > data && records[i].data + records[i].len <= data + size);
    }

    tfbus_ident_t identity;
    tfbus_parse_discover(data, size, &identity);

    uint8_t outputs = 0;
    tfbus_din8_cmd(data, size, &outputs);
}
