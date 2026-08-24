/*
 * mesh_msg_pkc — the frame layer for direct messages sealed to a person.
 *
 * SEPARATE FROM mesh_msg.c ON PURPOSE. That file does channel traffic, whose
 * whole cipher is AES-CTR: one mbedTLS source file. This one needs X25519 and
 * AES-CCM, which drag in elliptic curves, bignums and the cipher layer. Keeping
 * them apart is what lets the channel tests stay small and lets anything that
 * only speaks channels avoid paying for curve arithmetic it never calls.
 */
#include "mesh_msg.h"

#include <string.h>

#include "mesh_packet.h"
#include "mesh_pkc.h"
#include "mesh_proto.h"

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
