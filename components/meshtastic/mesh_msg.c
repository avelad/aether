#include "mesh_msg.h"

#include "mesh_pkc.h"

#include <string.h>

#include "mesh_crypt.h"

const char *mesh_channel_effective_name(const mesh_channel_t *ch)
{
    if (ch == NULL) return "";
    if (ch->name[0] != '\0') return ch->name;
    /* Channels::getName(): an empty stored name resolves to the preset's
     * display name, or to "Custom" when there is no preset. The empty string
     * itself is never what gets hashed. */
    if (ch->preset_name != NULL && ch->preset_name[0] != '\0') return ch->preset_name;
    return "Custom";
}

bool mesh_channel_prepare(mesh_channel_t *ch)
{
    if (ch == NULL) return false;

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
    ch->hash = mesh_channel_hash(mesh_channel_effective_name(ch), ch->key, ch->key_len);
    return true;
}

size_t mesh_msg_build(const mesh_channel_t *ch, const mesh_header_t *hdr,
                      const mesh_data_t *data, uint8_t *out, size_t cap)
{
    if (ch == NULL || hdr == NULL || data == NULL || out == NULL) return 0;
    if (cap < MESH_HEADER_LEN) return 0;

    /* Encode into the output buffer directly, past the header, then encrypt in
     * place. One copy instead of two, and the payload is bounded by what is
     * actually left rather than by a constant. */
    const size_t room = cap - MESH_HEADER_LEN;
    const size_t limit = (room < MESH_MAX_PAYLOAD_LEN) ? room : MESH_MAX_PAYLOAD_LEN;

    const size_t n = mesh_data_encode(data, out + MESH_HEADER_LEN, limit);
    if (n == 0) return 0;              /* did not fit, or nothing to say */

    uint8_t nonce[MESH_NONCE_LEN];
    mesh_nonce(hdr->from, hdr->id, nonce);
    if (!mesh_crypt_ctr(ch->key, ch->key_len, nonce, out + MESH_HEADER_LEN, n)) {
        /* Scrub rather than transmit a half-encrypted payload in the clear. */
        memset(out + MESH_HEADER_LEN, 0, n);
        return 0;
    }

    mesh_header_t h = *hdr;
    h.channel = ch->hash;              /* the key decides, not the caller */
    mesh_header_pack(&h, out);

    return MESH_HEADER_LEN + n;
}

bool mesh_msg_parse(const uint8_t *frame, size_t len,
                    const mesh_channel_t *channels, size_t n_channels,
                    uint8_t *scratch, size_t scratch_len, mesh_msg_t *out)
{
    if (frame == NULL || out == NULL || scratch == NULL) return false;

    memset(out, 0, sizeof *out);
    out->channel = -1;

    if (!mesh_header_unpack(frame, len, &out->header)) return false;

    const size_t payload_len = len - MESH_HEADER_LEN;
    if (payload_len > scratch_len) return false;

    /* A frame with a header and nothing else carries no Data. It is legal on
     * the wire and the router may still care about it, but there is nothing
     * here to hand up. */
    if (payload_len == 0) return false;

    for (size_t i = 0; i < n_channels; i++) {
        const mesh_channel_t *ch = &channels[i];
        if (!ch->enabled) continue;
        /* The hash is a hint, so this only skips work — a match proves
         * nothing and a miss is definite. */
        if (ch->hash != out->header.channel) continue;

        /* Fresh copy per attempt: CTR is destructive and the next channel needs
         * the original ciphertext. */
        memcpy(scratch, frame + MESH_HEADER_LEN, payload_len);

        uint8_t nonce[MESH_NONCE_LEN];
        mesh_nonce(out->header.from, out->header.id, nonce);
        if (!mesh_crypt_ctr(ch->key, ch->key_len, nonce, scratch, payload_len)) {
            continue;
        }

        /* The protobuf parse is the ONLY check that the key was right. See the
         * warning in the header: it is a weak one, and deliberately so —
         * Meshtastic itself has nothing stronger for channel traffic. */
        if (mesh_data_decode(scratch, payload_len, &out->data)) {
            out->channel = (int)i;
            return true;
        }
    }

    memset(&out->data, 0, sizeof out->data);
    return false;
}

/* ---------------------------------------------------------------- PKC ----
 *
 * Direct messages encrypted to a person rather than to a channel. These exist
 * because upstream REFUSES the alternative -- Router.cpp::perhapsDecode():
 *
 *     } else if (!owner.is_licensed && isToUs(p) &&
 *                decodedtmp.portnum == meshtastic_PortNum_TEXT_MESSAGE_APP) {
 *         LOG_WARN("Rejecting legacy DM");
 *         return DecodeState::DECODE_FAILURE;
 *
 * A text message that decrypts with a CHANNEL key and is addressed to that
 * node is dropped, unconditionally, on any firmware new enough to have this.
 * Broadcasts are untouched, which is exactly the shape of the bug that was
 * observed: channel messages arrived and every direct one vanished.
 *
 * The consequence is worth stating because it is not obvious: since the packet
 * never decodes, the line that rewrites p->channel from the hash to a channel
 * INDEX never runs either, so the byte stays 0x20 and the acknowledgement path
 * calls setActiveByIndex(32). There is no channel 32, so what comes back is
 * Routing error 6, NO_CHANNEL -- a message about their reply, not our packet,
 * which is what made it read as a channel problem for two rounds.
 *
 * The wire marker is the channel byte being ZERO, and upstream keys its whole
 * PKI branch on it. */

size_t mesh_msg_build_pkc(const uint8_t key[32], const mesh_header_t *hdr,
                          const mesh_data_t *data, uint32_t extra,
                          uint8_t *out, size_t cap)
{
    if (key == NULL || hdr == NULL || data == NULL || out == NULL) return 0;
    if (cap < MESH_HEADER_LEN + MESH_PKC_OVERHEAD + 1) return 0;

    /* PKC grows the payload by twelve bytes, so unlike the channel path this
     * cannot encrypt in place -- the plaintext is staged and the ciphertext
     * lands in the frame. */
    uint8_t plain[MESH_MAX_PAYLOAD_LEN];
    const size_t room = cap - MESH_HEADER_LEN;
    size_t limit = room - MESH_PKC_OVERHEAD;
    if (limit > sizeof plain) limit = sizeof plain;

    const size_t n = mesh_data_encode(data, plain, limit);
    if (n == 0) return 0;

    const size_t enc = mesh_pkc_encrypt(key, hdr->from, hdr->id, extra,
                                        plain, n, out + MESH_HEADER_LEN, room);
    memset(plain, 0, sizeof plain);
    if (enc == 0) return 0;

    mesh_header_t h = *hdr;
    h.channel = 0;                 /* the PKI marker -- see above */
    mesh_header_pack(&h, out);

    return MESH_HEADER_LEN + enc;
}

bool mesh_msg_parse_pkc(const uint8_t *frame, size_t len, const uint8_t key[32],
                        uint8_t *scratch, size_t scratch_len, mesh_msg_t *out)
{
    if (frame == NULL || key == NULL || scratch == NULL || out == NULL) return false;

    memset(out, 0, sizeof *out);
    out->channel = -1;             /* not a channel, and must not read as one */

    if (!mesh_header_unpack(frame, len, &out->header)) return false;
    if (out->header.channel != 0) return false;

    const size_t payload_len = len - MESH_HEADER_LEN;
    if (payload_len <= MESH_PKC_OVERHEAD) return false;

    const size_t n = mesh_pkc_decrypt(key, out->header.from, out->header.id,
                                      frame + MESH_HEADER_LEN, payload_len,
                                      scratch, scratch_len);
    /* Zero is the ordinary answer for a message meant for somebody else: the
     * tag simply did not verify. Not an error and not worth a line. */
    if (n == 0) return false;

    return mesh_data_decode(scratch, n, &out->data);
}
