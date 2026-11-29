/**
 * @file fuzz_tftp.c
 * @brief libFuzzer harness: TFTP request parsing, CLU path mapping and netascii decoding (bytes from
 * the network).
 */
#include "fuzz_check.h"
#include "tftp_proto.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void parse_request(const uint8_t *data, size_t size);
static void resolve_path(const char *filename);
static void decode_netascii(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    parse_request(data, size);
    decode_netascii(data, size);
    return 0;
}

static void parse_request(const uint8_t *data, size_t size)
{
    uint8_t *packet = malloc(size ? size : 1); // exact size: reads past the packet are caught
    memcpy(packet, data, size);
    uint16_t opcode;
    const char *filename;
    const char *mode;
    if (tftp_parse_request(packet, size, &opcode, &filename, &mode)) {
        const char *packet_end = (const char *)packet + size;
        FUZZ_REQUIRE(filename == (const char *)packet + 2 && filename[0]);
        FUZZ_REQUIRE(memchr(filename, 0, (size_t)(packet_end - filename)) != NULL);
        FUZZ_REQUIRE(mode > filename && mode < packet_end && memchr(mode, 0, (size_t)(packet_end - mode)) != NULL);
        resolve_path(filename);
    }
    free(packet);
}

/** @brief An accepted name maps to exactly one plain file in /fs/<drive>/. */
static void resolve_path(const char *filename)
{
    char resolved_path[80];
    if (!tftp_resolve_path("/fs", filename, resolved_path, sizeof resolved_path)) {
        return;
    }
    FUZZ_REQUIRE(strncmp(resolved_path, "/fs/", 4) == 0);
    FUZZ_REQUIRE(resolved_path[4] >= 'a' && resolved_path[4] <= 'z' && resolved_path[5] == '/');
    const char *name = resolved_path + 6;
    FUZZ_REQUIRE(name[0] && strcmp(name, ".") != 0 && strcmp(name, "..") != 0);
    for (const char *character = name; *character; character++) {
        FUZZ_REQUIRE(*character != '/' && *character != '\\' && *character != ':' &&
                     (unsigned char)*character >= 0x20);
    }
}

/** @brief Two chunks with a pending CR between them; each output fits the documented len + 1 bytes. */
static void decode_netascii(const uint8_t *data, size_t size)
{
    size_t first_length = size / 2;
    bool pending_cr = false;
    uint8_t *first_out = malloc(first_length + 1);
    size_t first_out_length = tftp_netascii_decode(data, first_length, first_out, &pending_cr);
    FUZZ_REQUIRE(first_out_length <= first_length + 1);
    size_t second_length = size - first_length;
    uint8_t *second_out = malloc(second_length + 1);
    size_t second_out_length = tftp_netascii_decode(data + first_length, second_length, second_out, &pending_cr);
    FUZZ_REQUIRE(second_out_length <= second_length + 1);
    free(first_out);
    free(second_out);
}
