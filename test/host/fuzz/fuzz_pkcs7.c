/**
 * @file fuzz_pkcs7.c
 * @brief libFuzzer harness: PKCS#7 padding check of decrypted UDP packets.
 */
#include "clu_keys.h"
#include "fuzz_check.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    uint8_t *block = malloc(size ? size : 1); // exact size: reads past the data are caught
    memcpy(block, data, size);
    int unpadded_length = clu_pkcs7_unpad(block, size);
    if (unpadded_length >= 0) {
        size_t padding_length = size - (size_t)unpadded_length;
        FUZZ_REQUIRE(size % 16 == 0 && padding_length >= 1 && padding_length <= 16);
        for (size_t i = (size_t)unpadded_length; i < size; i++) {
            FUZZ_REQUIRE(block[i] == padding_length);
        }
    }
    free(block);
    return 0;
}
