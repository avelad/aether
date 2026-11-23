#include "mesh_security.h"
#include "mbedtls/sha256.h"
#include <string.h>

bool mesh_signature_required(mesh_signature_policy_t p, bool aead, bool pki, uint32_t port)
{
    return p == MESH_SIGNATURE_STRICT && !aead && !pki && port != MESH_PORT_TRACEROUTE &&
           port != MESH_PORT_ROUTING && port != MESH_PORT_KEY_VERIFICATION;
}

bool mesh_should_sign(mesh_signature_policy_t p, bool aead, const mesh_header_t *h, const mesh_data_t *d)
{
    return h && d && p != MESH_SIGNATURE_COMPATIBLE && !aead && d->portnum != MESH_PORT_TRACEROUTE &&
           (h->to == MESH_NODE_BROADCAST || d->portnum == MESH_PORT_NODEINFO ||
               d->portnum == MESH_PORT_POSITION);
}

static bool ack_compute(const uint8_t key[32], uint32_t from, uint32_t to, uint32_t id,
    const uint8_t *routing, size_t len, uint8_t proof[8])
{
    if (!key || (!routing && len) || !id || to == MESH_NODE_BROADCAST) {
        return false;
    }
    uint8_t pad[64];
    uint8_t inner[32];
    uint8_t digest[32];
    uint8_t header[15] = {'a', 'c', 'k'};
    const uint32_t fields[] = {from, to, id};
    for (size_t i = 0; i < 3; i++) {
        for (size_t b = 0; b < 4; b++) {
            header[3 + i * 4 + b] = (uint8_t)(fields[i] >> (b * 8));
        }
    }
    for (size_t i = 0; i < sizeof pad; i++) {
        pad[i] = (i < 32 ? key[i] : 0) ^ 0x36;
    }
    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    bool ok = mbedtls_sha256_starts(&ctx, 0) == 0 && mbedtls_sha256_update(&ctx, pad, sizeof pad) == 0 &&
              mbedtls_sha256_update(&ctx, header, sizeof header) == 0 &&
              (!len || mbedtls_sha256_update(&ctx, routing, len) == 0) &&
              mbedtls_sha256_finish(&ctx, inner) == 0;
    for (size_t i = 0; i < sizeof pad; i++) {
        pad[i] = (i < 32 ? key[i] : 0) ^ 0x5c;
    }
    ok = ok && mbedtls_sha256_starts(&ctx, 0) == 0 && mbedtls_sha256_update(&ctx, pad, sizeof pad) == 0 &&
         mbedtls_sha256_update(&ctx, inner, sizeof inner) == 0 && mbedtls_sha256_finish(&ctx, digest) == 0;
    if (ok) {
        memcpy(proof, digest, 8);
    }
    mbedtls_sha256_free(&ctx);
    memset(pad, 0, sizeof pad);
    memset(inner, 0, sizeof inner);
    memset(digest, 0, sizeof digest);
    return ok;
}

bool mesh_ack_attach(
    const uint8_t key[32], uint32_t from, uint32_t to, uint32_t id, uint8_t *routing, size_t *len, size_t cap)
{
    if (!routing || !len || *len > cap || cap - *len < 10) {
        return false;
    }
    uint8_t proof[8];
    if (!ack_compute(key, from, to, id, routing, *len, proof)) {
        return false;
    }
    routing[(*len)++] = 0x22;
    routing[(*len)++] = 8;
    memcpy(routing + *len, proof, 8);
    *len += 8;
    return true;
}

mesh_ack_proof_t mesh_ack_verify(
    const uint8_t key[32], uint32_t from, uint32_t to, uint32_t id, const uint8_t *routing, size_t len)
{
    if ((!routing && len) || len > MESH_MAX_PAYLOAD_LEN) {
        return MESH_ACK_INVALID;
    }
    mesh_pb_reader_t r;
    mesh_pb_reader_init(&r, routing, len);
    size_t start = 0;
    size_t end = 0;
    const uint8_t *claimed = NULL;
    uint32_t field;
    uint8_t wire;
    while (r.pos < r.len) {
        const size_t pos = r.pos;
        if (!mesh_pb_tag(&r, &field, &wire)) {
            return MESH_ACK_INVALID;
        }
        if (field == 4) {
            size_t n;
            if (claimed || wire != MESH_PB_BYTES || !mesh_pb_bytes(&r, &claimed, &n) || n != 8) {
                return MESH_ACK_INVALID;
            }
            start = pos;
            end = r.pos;
        } else if (!mesh_pb_skip(&r, wire)) {
            return MESH_ACK_INVALID;
        }
    }
    if (!claimed) {
        return MESH_ACK_ABSENT;
    }
    if (!key) {
        return MESH_ACK_NO_KEY;
    }
    uint8_t plain[MESH_MAX_PAYLOAD_LEN];
    uint8_t expected[8];
    if (start && routing) {
        memcpy(plain, routing, start);
    }
    if (len > end) {
        memcpy(plain + start, routing + end, len - end);
    }
    if (!ack_compute(key, from, to, id, plain, start + len - end, expected)) {
        return MESH_ACK_NO_KEY;
    }
    unsigned diff = 0;
    for (size_t i = 0; i < 8; i++) {
        diff |= expected[i] ^ claimed[i];
    }
    return diff ? MESH_ACK_INVALID : MESH_ACK_VALID;
}
