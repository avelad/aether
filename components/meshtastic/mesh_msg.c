#include "mesh_msg.h"

#include <string.h>

#include "mesh_crypt.h"

const char *mesh_channel_effective_name(const mesh_channel_t *ch)
{
    if (ch == NULL) {
        return "";
    }
    if (ch->name[0] != '\0') {
        return ch->name;
    }
    /* Channels::getName(): an empty stored name resolves to the preset's
     * display name, or to "Custom" when there is no preset. The empty string
     * itself is never what gets hashed. */
    if (ch->preset_name != NULL && ch->preset_name[0] != '\0') {
        return ch->preset_name;
    }
    return "Custom";
}

bool mesh_channel_prepare(mesh_channel_t *ch)
{
    if (ch == NULL) {
        return false;
    }

    /* A name that is not terminated would run off the end in strlen() below,
     * and it arrives from a QR code or a config file. */
    ch->name[MESH_CHANNEL_NAME_MAX - 1] = '\0';

    const int n = mesh_key_expand(ch->psk, ch->psk_len, ch->key);
    if (n < 0) {
        /* Leave nothing half-configured: a channel with a stale key and a fresh
         * name would match hashes it cannot decrypt. */
        memset(ch->key, 0, sizeof ch->key);
        ch->key_len = 0;
        ch->hash = 0;
        ch->enabled = false;
        return false;
    }

    ch->key_len = (size_t)n;
    if (ch->use_aead && n == 0) {
        ch->enabled = false;
        return false;
    }
    ch->hash = mesh_channel_hash(mesh_channel_effective_name(ch), ch->key, ch->key_len);
    if (ch->use_aead) {
        ch->hash ^= 0xAE;
    }
    return true;
}

uint8_t mesh_channel_position_precision(const mesh_channel_t *ch, uint8_t requested)
{
    if (!ch || !ch->enabled || requested > 32) {
        return 0;
    }
    const mesh_psk_kind_t kind = mesh_psk_kind(ch->psk, ch->psk_len);
    const bool private_key = kind == MESH_PSK_AES128 || kind == MESH_PSK_AES256;
    return !private_key && requested > 15 ? 15 : requested;
}

size_t mesh_msg_build(
    const mesh_channel_t *ch, const mesh_header_t *hdr, const mesh_data_t *data, uint8_t *out, size_t cap)
{
    if (ch == NULL || hdr == NULL || data == NULL || out == NULL) {
        return 0;
    }
    if (cap < MESH_HEADER_LEN) {
        return 0;
    }

    /* Encode into the output buffer directly, past the header, then encrypt in
     * place. One copy instead of two, and the payload is bounded by what is
     * actually left rather than by a constant. */
    const size_t room = cap - MESH_HEADER_LEN;
    const size_t overhead = ch->use_aead ? MESH_AEAD_TAG_LEN : 0;
    if (room <= overhead) {
        return 0;
    }
    const size_t limit = (room < MESH_MAX_PAYLOAD_LEN ? room : MESH_MAX_PAYLOAD_LEN) - overhead;

    const size_t n = mesh_data_encode(data, out + MESH_HEADER_LEN, limit);
    if (n == 0) {
        return 0;              /* did not fit, or nothing to say */
    }

    uint8_t nonce[MESH_NONCE_LEN];
    mesh_nonce(hdr->from, hdr->id, nonce);
    const bool encrypted = ch->use_aead
                               ? mesh_crypt_ccm(true, ch->key, ch->key_len, hdr->from, hdr->to, hdr->id,
                                     out + MESH_HEADER_LEN, n, out + MESH_HEADER_LEN, room)
                               : mesh_crypt_ctr(ch->key, ch->key_len, nonce, out + MESH_HEADER_LEN, n);
    if (!encrypted) {
        /* Scrub rather than transmit a half-encrypted payload in the clear. */
        memset(out + MESH_HEADER_LEN, 0, n);
        return 0;
    }

    mesh_header_t h = *hdr;
    h.channel = ch->hash;              /* the key decides, not the caller */
    mesh_header_pack(&h, out);

    return MESH_HEADER_LEN + n + overhead;
}

bool mesh_msg_parse(const uint8_t *frame, size_t len, const mesh_channel_t *channels, size_t n_channels,
    uint8_t *scratch, size_t scratch_len, mesh_msg_t *out)
{
    if (frame == NULL || out == NULL || scratch == NULL) {
        return false;
    }

    memset(out, 0, sizeof *out);
    out->channel = -1;

    if (!mesh_header_unpack(frame, len, &out->header)) {
        return false;
    }

    const size_t payload_len = len - MESH_HEADER_LEN;
    if (payload_len > scratch_len) {
        return false;
    }

    /* A frame with a header and nothing else carries no Data. It is legal on
     * the wire and the router may still care about it, but there is nothing
     * here to hand up. */
    if (payload_len == 0) {
        return false;
    }

    for (size_t i = 0; i < n_channels; i++) {
        const mesh_channel_t *ch = &channels[i];
        if (!ch->enabled) {
            continue;
        }
        /* The hash is a hint, so this only skips work — a match proves
         * nothing and a miss is definite. */
        if (ch->hash != out->header.channel) {
            continue;
        }

        /* Fresh copy per attempt: CTR is destructive and the next channel needs
         * the original ciphertext. */
        memcpy(scratch, frame + MESH_HEADER_LEN, payload_len);

        uint8_t nonce[MESH_NONCE_LEN];
        mesh_nonce(out->header.from, out->header.id, nonce);
        const bool decrypted =
            ch->use_aead ? mesh_crypt_ccm(false, ch->key, ch->key_len, out->header.from, out->header.to,
                               out->header.id, frame + MESH_HEADER_LEN, payload_len, scratch, scratch_len)
                         : mesh_crypt_ctr(ch->key, ch->key_len, nonce, scratch, payload_len);
        if (!decrypted) {
            continue;
        }

        /* CTR relies on the protobuf parse to reject a wrong key. AEAD has
         * already checked its tag and never falls back to CTR. */
        const size_t plain_len = payload_len - (ch->use_aead ? MESH_AEAD_TAG_LEN : 0);
        if (mesh_data_decode(scratch, plain_len, &out->data)) {
            out->channel = (int)i;
            return true;
        }
    }

    memset(&out->data, 0, sizeof out->data);
    return false;
}
