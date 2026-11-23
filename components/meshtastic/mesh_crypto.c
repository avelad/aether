#include "mesh_crypto.h"

#include <string.h>

/* Channels.h, tag v2.7.26.54e0d8d. Published, deliberately: this is the key the
 * public default channel uses. */
const uint8_t MESH_DEFAULT_PSK[16] = {
    0xd4,
    0xf1,
    0xbb,
    0x3a,
    0x20,
    0x29,
    0x07,
    0x59,
    0xf0,
    0xbc,
    0xff,
    0xab,
    0xcf,
    0x4e,
    0x69,
    0x01,
};

int mesh_key_expand(const uint8_t *psk, size_t psk_len, uint8_t out[MESH_KEY_MAX])
{
    if (!out) {
        return -1;
    }
    if (!psk && psk_len > 0) {
        return -1;
    }
    if (psk_len > MESH_KEY_MAX) {
        return -1;
    }

    /* Zero first: every short form below is defined as "the given bytes, then
     * zeros", so padding is the default rather than a separate step. */
    memset(out, 0, MESH_KEY_MAX);

    if (psk_len == 0) {
        return 0;                    /* clear text */
    }

    if (psk_len == 1) {
        const uint8_t index = psk[0];
        if (index == 0) {
            return 0;                  /* explicitly off */
        }
        memcpy(out, MESH_DEFAULT_PSK, sizeof MESH_DEFAULT_PSK);
        /* "index of 1 means no change vs defaultPSK" — Channels.cpp. The add
         * wraps at 256 by construction, which upstream also relies on. */
        out[sizeof MESH_DEFAULT_PSK - 1] = (uint8_t)(out[sizeof MESH_DEFAULT_PSK - 1] + index - 1);
        return (int)sizeof MESH_DEFAULT_PSK;
    }

    memcpy(out, psk, psk_len);
    return (psk_len <= 16) ? 16 : 32;              /* pad up to the nearest size */
}

mesh_psk_kind_t mesh_psk_kind(const uint8_t *psk, size_t psk_len)
{
    if (psk_len == 0 || psk == NULL) {
        return MESH_PSK_NONE;
    }
    if (psk_len == 1) {
        return psk[0] == 0 ? MESH_PSK_NONE : MESH_PSK_KNOWN;
    }
    /* The default key written out, or one of its variants: only the last byte
     * differs between them (mesh_key_expand), so the first fifteen decide. */
    if (psk_len == sizeof MESH_DEFAULT_PSK &&
        memcmp(psk, MESH_DEFAULT_PSK, sizeof MESH_DEFAULT_PSK - 1) == 0) {
        return MESH_PSK_KNOWN;
    }
    if (psk_len == 16) {
        return MESH_PSK_AES128;
    }
    if (psk_len == 32) {
        return MESH_PSK_AES256;
    }
    return MESH_PSK_WEAK;
}

uint8_t mesh_channel_hash(const char *name, const uint8_t *key, size_t key_len)
{
    uint8_t h = 0;
    if (name) {
        for (const char *p = name; *p; p++) {
            h ^= (uint8_t)*p;
        }
    }
    if (key) {
        for (size_t i = 0; i < key_len; i++) {
            h ^= key[i];
        }
    }
    return h;
}

void mesh_nonce(uint32_t from_node, uint64_t packet_id, uint8_t out[MESH_NONCE_LEN])
{
    if (!out) {
        return;
    }
    memset(out, 0, MESH_NONCE_LEN);
    for (int i = 0; i < 8; i++) {
        out[i] = (uint8_t)((packet_id >> (8 * i)) & 0xFF);
    }
    for (int i = 0; i < 4; i++) {
        out[8 + i] = (uint8_t)((from_node >> (8 * i)) & 0xFF);
    }
}
