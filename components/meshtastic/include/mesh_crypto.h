/*
 * Meshtastic channel keys, the channel hash, and the AES-CTR nonce.
 *
 * Everything here is transcribed from the firmware at tag v2.7.26.54e0d8d
 * (src/mesh/Channels.cpp, src/mesh/Channels.h, src/mesh/CryptoEngine.cpp) and
 * not from documentation, because every value in this file is the dangerous
 * kind of detail: get the PSK expansion or the nonce byte order wrong and
 * nothing fails — packets simply never decode, on both sides, silently.
 *
 * WHAT IS DELIBERATELY NOT HERE: AES itself. This file computes the key, the
 * hash and the nonce, which are the parts that are ours to get right and are
 * pure enough to test on a host with no dependencies at all. The block cipher
 * is mbedTLS's (see mesh_crypt.c), because a project should not carry its own
 * AES.
 *
 * A NOTE ON WHAT THE ENCRYPTION IS WORTH. The default channel key is published
 * in the Meshtastic source — it is reproduced below, from Channels.h. A channel
 * using it is readable by anyone with the same firmware. It stops a passer-by
 * with an SDR, not an interested party. Any screen that shows a channel using
 * the default key has to say so.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MESH_KEY_MAX      32
#define MESH_NONCE_LEN    16

/* The published default channel key (Channels.h `defaultpsk`). AES-128. */
extern const uint8_t MESH_DEFAULT_PSK[16];

/* Expand a channel's stored PSK into the key actually used.
 *
 * The stored form is not the key. Meshtastic's short forms are:
 *   length 0        no encryption at all
 *   length 1        an INDEX into the default key, not a key:
 *                     0 -> encryption off
 *                     n -> MESH_DEFAULT_PSK with its last byte + (n - 1)
 *                   This is why the ubiquitous "AQ==" (a single 0x01) means
 *                   "the default key unchanged".
 *   length < 16     a truncated AES-128 key, zero-padded to 16
 *   16              AES-128, used as-is
 *   17..31          a truncated AES-256 key, zero-padded to 32
 *   32              AES-256, used as-is
 *
 * Returns the resulting key length in bytes (0, 16 or 32), or -1 if `psk` is
 * NULL or longer than MESH_KEY_MAX. A return of 0 means the channel is in
 * clear text — callers must treat that as a state, not as an error. */
int mesh_key_expand(const uint8_t *psk, size_t psk_len, uint8_t out[MESH_KEY_MAX]);

/* WHO CAN READ A CHANNEL, from its stored PSK -- the question a screen has to
 * answer before somebody writes on it.
 *
 *   NONE    clear text: length 0, or the one-byte index 0
 *   KNOWN   the published default key or one of its one-byte variants (index
 *           1..255, "AQ==" and friends), or that same key spelled out in full.
 *           It encrypts; it does not keep anybody out
 *   WEAK    a key of any other length, which the firmware zero-pads: 3 bytes
 *           of secret behind 13 zeros is AES-128 in name only
 *   AES128  16 bytes that are not the default key
 *   AES256  32 bytes */
typedef enum {
    MESH_PSK_NONE = 0,
    MESH_PSK_KNOWN,
    MESH_PSK_WEAK,
    MESH_PSK_AES128,
    MESH_PSK_AES256,
} mesh_psk_kind_t;

mesh_psk_kind_t mesh_psk_kind(const uint8_t *psk, size_t psk_len);

/* The channel hash carried in the header's `channel` byte.
 *
 * A plain XOR of the channel name's bytes with the EXPANDED key's bytes
 * (Channels::generateHash). It is a decode hint, not a checksum and not an
 * identifier: collisions are expected and a receiver tries every channel whose
 * hash matches.
 *
 * `name` is the channel's EFFECTIVE name, which is not always the stored one:
 * the firmware stores the primary channel's name as "" and then hashes whatever
 * Channels::getName() returns, which substitutes the preset's display name
 * ("LongFast") or "Custom". Use mesh_channel_effective_name() rather than
 * reaching for the stored field -- hashing "" produces a channel byte no real
 * node ever sends.
 *
 * `key`/`key_len` must be the output of mesh_key_expand(), not the stored PSK. */
uint8_t mesh_channel_hash(const char *name, const uint8_t *key, size_t key_len);

/* Build the 16-byte AES-CTR initial counter block (CryptoEngine::initNonce).
 *
 *   bytes 0-7    packet id, as a little-endian uint64
 *   bytes 8-11   the sending node number, little-endian
 *   bytes 12-15  zero
 *
 * The packet id is a uint32 on the wire but occupies eight bytes here; the top
 * four are zero. The trailing zeros are the counter, which is why the firmware
 * sets a counter size of 4 — only the last four bytes increment per block. Any
 * CTR implementation that increments the whole 16-byte block agrees with that
 * for messages this short, since 255 bytes is 16 blocks and cannot carry into
 * byte 11. */
void mesh_nonce(uint32_t from_node, uint64_t packet_id, uint8_t out[MESH_NONCE_LEN]);

#ifdef __cplusplus
}
#endif
