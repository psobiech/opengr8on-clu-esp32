/**
 * @file fuzz_http_head.c
 * @brief libFuzzer harness: HTTP request head parser (GATE HttpListener, bytes from the network).
 */
#include "fuzz_check.h"
#include "http_proto.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void require_inside(const char *text, const char *buffer, int head_length);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    char *request_buffer = malloc(size + 1); // the parser writes a NUL at buf[len]
    memcpy(request_buffer, data, size);
    http_req_head_t head;
    int head_length = http_parse_head(request_buffer, size, &head);
    FUZZ_REQUIRE(head_length >= -1 && head_length <= (int)size);
    if (head_length > 0) {
        FUZZ_REQUIRE(head.method == request_buffer && head.method[0]);
        require_inside(head.path, request_buffer, head_length);
        FUZZ_REQUIRE(head.path[0] == '/');
        if (head.query[0]) {
            require_inside(head.query, request_buffer, head_length);
        }
        require_inside(head.headers, request_buffer, head_length);
    }
    free(request_buffer);
    return 0;
}

/** @brief @p text starts and ends (NUL included) inside the parsed head. */
static void require_inside(const char *text, const char *buffer, int head_length)
{
    FUZZ_REQUIRE(text >= buffer && text < buffer + head_length);
    FUZZ_REQUIRE(memchr(text, 0, (size_t)(buffer + head_length - text)) != NULL);
}
