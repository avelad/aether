/*
 * The channel cipher. Separate header from mesh_crypto.h because this one pulls
 * in mbedTLS and that one deliberately pulls in nothing.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mesh_crypto.h"   /* MESH_NONCE_LEN */

#ifdef __cplusplus
extern "C" {
#endif

/* Encrypt or decrypt `data` in place — AES-CTR is the same operation both ways.
 *
 * `key`/`key_len` come from mesh_key_expand(); a key_len of 0 means the channel
 * is unencrypted and the data is left untouched (returns true — that is a
 * channel setting, not a failure). `nonce` comes from mesh_nonce().
 *
 * Returns false only on a bad argument or an mbedTLS failure. It CANNOT tell
 * you the key was wrong: CTR has no authentication, so a wrong key produces
 * plausible rubbish and returns true. Whatever parses the plaintext is the only
 * thing that will notice. */
bool mesh_crypt_ctr(const uint8_t *key, size_t key_len,
                    const uint8_t nonce[MESH_NONCE_LEN],
                    uint8_t *data, size_t len);

#define MESH_AEAD_TAG_LEN 12
/* Channel AEAD: 13-byte nonce, AAD = LE32(from) || LE32(to), 12-byte tag.
 * Unlike PKI there is no extra nonce trailer. Safe with overlapping buffers. */
bool mesh_crypt_ccm(bool encrypt, const uint8_t *key, size_t key_len,
                    uint32_t from, uint32_t to, uint32_t packet_id,
                    const uint8_t *in, size_t len, uint8_t *out, size_t cap);

#ifdef __cplusplus
}
#endif
