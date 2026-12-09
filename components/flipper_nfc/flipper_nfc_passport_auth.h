/* eMRTD authenticity: Passive Authentication (ICAO Doc 9303 part 11 §5.1,
 * part 10 §4.6.2) and Chip Authentication (part 11 §6.2, BSI TR-03110). */
#pragma once
#include "nfc_content.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* A country signing CA's RSA public key, identified by its subject Name. */
typedef struct {
    const char *name;
    const uint8_t *subject;
    size_t subject_size;
    const uint8_t *modulus;
    size_t modulus_size;
    uint32_t exponent;
} flipper_csca_key_t;

extern const flipper_csca_key_t flipper_csca_keys[];
extern const size_t flipper_csca_key_count;

/* A data group exactly as read from the chip, tag and length included. */
typedef struct {
    uint8_t number;
    const uint8_t *data;
    size_t size;
} flipper_passport_group_t;

/* Checks EF.SOD: each group's hash against the signed LDS security object,
 * the Document Signer's signature over it, and the Document Signer
 * certificate against `keys`. Fills hashes, signature, csca and csca_name.
 * Validity dates are not checked: the reader has no trusted clock. */
void flipper_passport_verify(const uint8_t *sod, size_t sod_size, const flipper_passport_group_t *groups,
    size_t count, const flipper_csca_key_t *keys, size_t key_count, nfc_passport_t *out);

#ifdef __cplusplus
}
#endif
