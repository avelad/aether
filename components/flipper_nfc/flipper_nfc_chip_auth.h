/* Chip Authentication with the key DG14 publishes (ICAO Doc 9303 part 11 §6.2). */
#pragma once
#include "flipper_nfc_passport_i.h"
#include <mbedtls/ecp.h>
#ifdef __cplusplus
extern "C" {
#endif

#define FLIPPER_CHIP_AUTH_POINT_MAX 133u /* uncompressed P-521 */

typedef struct {
    uint8_t protocol[10];
    size_t protocol_size;
    bool aes;
    bool has_key_id;
    unsigned key_id;
    mbedtls_ecp_group_id curve;
    uint8_t point[FLIPPER_CHIP_AUTH_POINT_MAX];
    size_t point_size;
} flipper_chip_auth_t;

/* The first ECDH ChipAuthenticationInfo with 3DES or AES-128 and its key. */
bool flipper_chip_auth_parse(const uint8_t *dg14, size_t size, flipper_chip_auth_t *out);

/* Runs the protocol in `session`, which then carries the new keys, and
 * proves them by re-reading the first four bytes of DG1 (`check`). Returns
 * an nfc_check_t: OK, FAILED when the chip's answer does not authenticate,
 * NOT_DONE when the chip refused the command. */
uint8_t flipper_chip_auth_run(const flipper_type4_io_t *io, PassportSession *session,
    const flipper_chip_auth_t *ca, const uint8_t check[4]);

#ifdef __cplusplus
}
#endif
