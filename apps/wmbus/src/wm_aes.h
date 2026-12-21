/*
 * AES-128 for wM-Bus security modes 5 and 7 (EN 13757-7): the block cipher
 * (FIPS-197), CBC decryption (SP 800-38A) and CMAC (RFC 4493, SP 800-38B).
 * The app API carries no cipher, so the app has its own; test/host/
 * test_wmbus.c checks it against the vectors those documents print.
 *
 * Small and slow on purpose: a meter sends a frame every few minutes and a
 * frame is at most 16 blocks, so tables are computed, not stored.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t rk[176]; /* the 11 round keys */
} wm_aes_t;

void wm_aes_init(wm_aes_t *a, const uint8_t key[16]);
void wm_aes_encrypt(const wm_aes_t *a, const uint8_t in[16], uint8_t out[16]);
void wm_aes_decrypt(const wm_aes_t *a, const uint8_t in[16], uint8_t out[16]);

/* CBC decryption of n bytes (a multiple of 16), in place allowed. */
void wm_aes_cbc_decrypt(const wm_aes_t *a, const uint8_t iv[16], const uint8_t *in, uint8_t *out, size_t n);

/* The 16-byte CMAC of n bytes under key. */
void wm_aes_cmac(const uint8_t key[16], const uint8_t *msg, size_t n, uint8_t mac[16]);

#ifdef __cplusplus
}
#endif
