/*
 * A whole frame: header, encrypted Data, and the channel it belongs to.
 *
 * This is where the four pieces below it meet — mesh_packet (the 16 bytes),
 * mesh_crypto (key, hash, nonce), mesh_crypt (the cipher) and mesh_proto (the
 * payload) — and it is the layer M1's gate is about: build a text message,
 * put it on the air, take it off again.
 *
 * HOW RECEIVING ACTUALLY WORKS, because it is not obvious. The header carries a
 * one-byte channel *hash*, not a channel number. Collisions are expected. So a
 * receiver walks every configured channel whose hash matches, decrypts a copy
 * with that channel's key, and asks the protobuf parser whether the result
 * makes sense. The first channel that yields a parseable Data wins.
 *
 * On CTR channels a successful decode is not proof of identity. CTR has no
 * authentication: a wrong key produces plausible rubbish, and the only thing
 * standing between rubbish and acceptance is whether it happens to parse as a
 * protobuf. Short payloads sometimes will. Nothing above this layer should
 * treat "it decoded" as "the sender is who the header says". Channel AEAD
 * authenticates the group key; mesh_security verifies individual signatures.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mesh_crypto.h"
#include "mesh_packet.h"
#include "mesh_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Meshtastic allows 12 bytes of channel name including the terminator. Channel
 * slots are local configuration indices; Aether supports more local channels
 * than the eight slots exposed by stock Meshtastic clients. On-air packets
 * identify channels by hash, not by this slot number. */
#define MESH_CHANNEL_NAME_MAX 12
#define MESH_CHANNEL_SLOTS    32

/* A configured channel, with the values derived from its PSK cached.
 *
 * `name` is the STORED name, and an empty one does NOT hash as empty. The
 * firmware stores the primary channel's name as "" but hashes what
 * Channels::getName() returns, and that substitutes the preset's display name —
 * so the default channel hashes "LongFast", not "". Set `preset_name` to the
 * preset in use and mesh_channel_prepare() applies the same rule.
 *
 * This is worth spelling out: hashing the empty string
 * produces a channel byte no real node ever sends, so every default-channel
 * message from every other node is skipped as a hash miss, and the radio looks
 * broken rather than misconfigured.
 *
 * Call mesh_channel_prepare() after changing name or psk, or the cached key and
 * hash go stale and the channel silently stops matching anything. */
typedef struct {
    char     name[MESH_CHANNEL_NAME_MAX];
    /* The preset's display name, used when `name` is empty. NULL or empty with
     * an empty `name` means a custom modem config, which the firmware calls
     * "Custom" and hashes as such. */
    const char *preset_name;
    uint8_t  psk[MESH_KEY_MAX];
    size_t   psk_len;
    bool     enabled;
    bool     use_aead;    /* ChannelSettings field 8; AES-CCM instead of CTR */
    uint8_t  position_precision; /* local opt-in: 0 denies position on this channel */

    /* Derived — do not set by hand. */
    uint8_t  key[MESH_KEY_MAX];
    size_t   key_len;
    uint8_t  hash;
} mesh_channel_t;

/* Fill in key, key_len and hash from name, preset_name and psk. Returns false if
 * the PSK is malformed, in which case the channel is left disabled rather than
 * half-set. */
bool mesh_channel_prepare(mesh_channel_t *ch);
/* Public/default/unencrypted channels never reveal more than 15 bits. */
uint8_t mesh_channel_position_precision(const mesh_channel_t *ch, uint8_t requested);

/* What this channel's name resolves to for hashing — the stored name, or the
 * preset name, or "Custom". Never NULL. Exposed because the frequency slot is
 * derived from the same string, so the two cannot be allowed to disagree. */
const char *mesh_channel_effective_name(const mesh_channel_t *ch);

/* What came off the air, once a channel claimed it. */
typedef struct {
    mesh_header_t header;
    mesh_data_t   data;      /* .payload points into the caller's scratch buffer */
    int           channel;   /* index into the channel array, or -1 if in clear */
} mesh_msg_t;

/* Build a complete frame. `ch` supplies the key and the header's channel hash;
 * pass a channel with key_len 0 for an unencrypted channel.
 *
 * The header's `channel` field is overwritten with the channel's hash — the
 * caller does not get to disagree with the key it just encrypted under.
 *
 * Returns the frame length, or 0 if it did not fit in `cap` or the Data would
 * not encode. Never returns a partial frame. */
size_t mesh_msg_build(const mesh_channel_t *ch, const mesh_header_t *hdr,
                      const mesh_data_t *data, uint8_t *out, size_t cap);

/* Take a frame apart.
 *
 * `scratch` receives the decrypted payload and must be at least
 * MESH_MAX_PAYLOAD_LEN; `out->data.payload` points into it, so it has to
 * outlive the result. Decryption cannot be done in place because a frame may be
 * tried against several channels and each attempt destroys the ciphertext.
 *
 * Returns false if the frame is too short, or if no configured channel produced
 * a parseable Data — which is the normal outcome for traffic on a channel we
 * are not a member of, not an error worth logging loudly. */
bool mesh_msg_parse(const uint8_t *frame, size_t len,
                    const mesh_channel_t *channels, size_t n_channels,
                    uint8_t *scratch, size_t scratch_len, mesh_msg_t *out);

/* The same two, for a direct message encrypted to a NODE instead of a channel.
 *
 * `key` is the shared AES key from mesh_pkc_shared(), not a raw public key.
 * Both mark and expect a channel byte of zero, which is how upstream tells the
 * two apart. `extra` is the four-byte wire nonce: callers pass a fresh random
 * one per message, and the decoder recovers it from the trailer.
 *
 * These exist because upstream drops channel-encrypted direct text messages
 * outright -- see the block comment in mesh_msg.c for the code that does it. */
size_t mesh_msg_build_pkc(const uint8_t key[32], const mesh_header_t *hdr,
                          const mesh_data_t *data, uint32_t extra,
                          uint8_t *out, size_t cap);

bool mesh_msg_parse_pkc(const uint8_t *frame, size_t len, const uint8_t key[32],
                        uint8_t *scratch, size_t scratch_len, mesh_msg_t *out);

#ifdef __cplusplus
}
#endif
