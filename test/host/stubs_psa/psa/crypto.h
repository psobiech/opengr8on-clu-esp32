// Host stub: the PSA crypto calls of clu_satel.c, defined by test_satel.c (a fake cipher, not AES).
// Kept out of stubs/: test_crypto.c builds against the real mbedtls PSA headers with -Istubs first.
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef int32_t psa_status_t;
typedef uint32_t psa_key_id_t;
typedef uint32_t psa_algorithm_t;
typedef struct {
    uint16_t type;
    size_t bits;
    uint32_t usage;
    psa_algorithm_t algorithm;
} psa_key_attributes_t;

#define PSA_SUCCESS             ((psa_status_t)0)
#define PSA_ERROR_GENERIC_ERROR ((psa_status_t)-132)
#define PSA_KEY_ATTRIBUTES_INIT {0}
#define PSA_KEY_TYPE_AES        ((uint16_t)0x2400)
#define PSA_KEY_USAGE_ENCRYPT   ((uint32_t)0x0100)
#define PSA_KEY_USAGE_DECRYPT   ((uint32_t)0x0200)
#define PSA_ALG_ECB_NO_PADDING  ((psa_algorithm_t)0x04404400)

static inline void psa_set_key_type(psa_key_attributes_t *attributes, uint16_t type) { attributes->type = type; }
static inline void psa_set_key_bits(psa_key_attributes_t *attributes, size_t bits) { attributes->bits = bits; }
static inline void psa_set_key_usage_flags(psa_key_attributes_t *attributes, uint32_t usage) { attributes->usage = usage; }
static inline void psa_set_key_algorithm(psa_key_attributes_t *attributes, psa_algorithm_t algorithm)
{
    attributes->algorithm = algorithm;
}

psa_status_t psa_import_key(const psa_key_attributes_t *attributes, const uint8_t *data, size_t data_length,
                            psa_key_id_t *key);
psa_status_t psa_destroy_key(psa_key_id_t key);
psa_status_t psa_cipher_encrypt(psa_key_id_t key, psa_algorithm_t algorithm, const uint8_t *input, size_t input_length,
                                uint8_t *output, size_t output_size, size_t *output_length);
psa_status_t psa_cipher_decrypt(psa_key_id_t key, psa_algorithm_t algorithm, const uint8_t *input, size_t input_length,
                                uint8_t *output, size_t output_size, size_t *output_length);
