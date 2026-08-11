/*
 * mesh_pkc — direct messages encrypted TO A PERSON, not to a channel.
 *
 * Phase 6v2's first item, and the reason it stopped being a nice-to-have: until
 * this exists a "direct" message is encrypted with the CHANNEL key, so on the
 * default channel — whose key is published — everybody can read it. Meshtastic
 * fixed that in firmware 2.5.0 and we did not.
 *
 * ============================ THE WIRE FORMAT ============================
 * Read out of meshtastic/firmware's CryptoEngine.cpp, not remembered. Every
 * number here is one this has to match exactly or the two ends produce
 * different ciphertext and neither notices until nothing decodes.
 *
 *   KEY   X25519(our private, their public) -> 32 bytes, then SHA-256 of that,
 *         and the 32-byte hash IS the AES key. The raw DH output is never used
 *         directly.
 *
 *   NONCE A 16-byte buffer is built, and then ONLY ITS FIRST 8 BYTES are used:
 *
 *           offset 0..7   packet id, little-endian uint64
 *           offset 8..11  sender node number      <- written, never used
 *           offset 4..7   extra nonce, WHEN NON-ZERO, overwriting the top
 *                         half of the packet id
 *
 *         So the effective 8-byte CCM nonce is the packet id's low four bytes
 *         followed by the extra nonce. THE SENDER'S NODE NUMBER DOES NOT ENTER
 *         IT: it lands at offset 8, past the length passed to AES-CCM. That is
 *         upstream's behaviour and therefore ours; it also explains why the
 *         extra nonce exists at all, since 32 bits of packet id alone would
 *         collide long before a device's lifetime is out.
 *
 *   AEAD  AES-CCM, 32-byte key, 8-byte nonce, NO associated data, 8-byte tag.
 *
 *   FRAME ciphertext ‖ tag(8) ‖ extra nonce(4). Twelve bytes of overhead, and
 *         the decoder finds the trailer at `len - 12`.
 * =========================================================================
 *
 * WHAT THIS FILE DOES NOT DO: decide when to use PKC. That is the router's
 * question — a DM to a node whose public key we have, versus one to a node that
 * has never told us — and it belongs with the packet path, not with the maths.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MESH_PKC_KEY_LEN    32   /* X25519 public and private, and the AES key */
#define MESH_PKC_TAG_LEN     8
#define MESH_PKC_EXTRA_LEN   4
#define MESH_PKC_OVERHEAD   (MESH_PKC_TAG_LEN + MESH_PKC_EXTRA_LEN)

/* Generate a key pair. The private half never leaves the device and the public
 * half rides in NodeInfo.
 *
 * Returns false if the random source fails, and that failure MUST be fatal to
 * the caller: a key pair from a broken RNG is worse than none, because it looks
 * exactly like a working one. */
bool mesh_pkc_keypair(uint8_t priv[MESH_PKC_KEY_LEN], uint8_t pub[MESH_PKC_KEY_LEN]);

/* The public key for a private one we already hold — for loading a stored key
 * pair back without keeping both halves on disk. */
bool mesh_pkc_public(const uint8_t priv[MESH_PKC_KEY_LEN], uint8_t pub[MESH_PKC_KEY_LEN]);

/* X25519 then SHA-256. `out` is the AES key, not the raw shared point. */
bool mesh_pkc_shared(const uint8_t priv[MESH_PKC_KEY_LEN],
                     const uint8_t remote_pub[MESH_PKC_KEY_LEN],
                     uint8_t out[MESH_PKC_KEY_LEN]);

/* The 8 bytes AES-CCM actually gets. Exposed because it is the single most
 * breakable thing in this file and a test that cannot see it cannot pin it. */
void mesh_pkc_nonce(uint32_t from_node, uint64_t packet_id, uint32_t extra,
                    uint8_t out[8]);

/* Encrypt `len` bytes into `out`, which needs len + MESH_PKC_OVERHEAD room.
 * Returns the written length, or 0.
 *
 * `extra` is the 4-byte nonce that goes on the wire. Callers pass a random one
 * per message; it is a parameter rather than generated here so a test can pin
 * the output. */
size_t mesh_pkc_encrypt(const uint8_t key[MESH_PKC_KEY_LEN],
                        uint32_t from_node, uint64_t packet_id, uint32_t extra,
                        const uint8_t *in, size_t len, uint8_t *out, size_t cap);

/* The inverse. Reads the trailer to recover `extra`, so the caller does not
 * supply it. Returns the plaintext length, or 0 when the tag does not verify —
 * which is the ordinary answer for a message meant for somebody else, and must
 * not be logged as an attack. */
size_t mesh_pkc_decrypt(const uint8_t key[MESH_PKC_KEY_LEN],
                        uint32_t from_node, uint64_t packet_id,
                        const uint8_t *in, size_t len, uint8_t *out, size_t cap);

#ifdef __cplusplus
}
#endif
