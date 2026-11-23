#include "mesh_security.h"

/* XEdDSA.h declares two file-local helpers which it defines only in its own
 * .cpp. GCC diagnoses those at end of this TU, after an include diagnostic pop.
 * Keep the exception here, solely for that unmodified upstream header. */
#pragma GCC diagnostic ignored "-Wunused-function"
#include "XEdDSA.h"
#include "RNG.h"
#include "Crypto.h"
#include <cstring>
#ifdef ESP_PLATFORM
#include "esp_random.h"
#else
#include <cstdlib>
#endif

/* Upstream's unused key-generation entry points reference this RNG. Signing
 * itself takes explicit fresh entropy and never calls these entry points. */
RNGClass CryptRNG;
RNGClass::RNGClass()
    : block{},
      stream{},
      credits(0),
      firstSave(0),
      initialized(0),
      trngPending(0),
      timer(0),
      timeout(0),
      noiseSources{},
      count(0),
      trngPosn(0)
{
}
RNGClass::~RNGClass()
{
    clean(block);
    clean(stream);
}
void RNGClass::rand(uint8_t *out, size_t len)
{
#ifdef ESP_PLATFORM
    esp_fill_random(out, len);
#else
    arc4random_buf(out, len);
#endif
}

static size_t signing_bytes(const mesh_header_t *h, const mesh_data_t *d, uint8_t *out)
{
    if (!h || !d || d->payload_len > MESH_MAX_PAYLOAD_LEN || (d->payload_len && !d->payload)) {
        return 0;
    }
    out[0] = 1;
    const uint32_t fields[] = {h->from, h->id, h->to, d->portnum, d->request_id, d->reply_id, d->emoji,
        d->has_bitfield ? d->bitfield : 0};
    for (size_t i = 0; i < 8; i++) {
        for (size_t b = 0; b < 4; b++) {
            out[1 + i * 4 + b] = (uint8_t)(fields[i] >> (8 * b));
        }
    }
    out[33] = (d->want_response ? 1 : 0) | (d->has_bitfield ? 2 : 0);
    if (d->payload_len) {
        memcpy(out + 34, d->payload, d->payload_len);
    }
    return 34 + d->payload_len;
}

bool mesh_sign(const uint8_t private_key[32], const mesh_header_t *h, const mesh_data_t *d,
    const uint8_t random[32], uint8_t signature[64])
{
    if (!private_key || !random || !signature) {
        return false;
    }
    uint8_t message[34 + MESH_MAX_PAYLOAD_LEN];
    uint8_t scalar[32];
    uint8_t ed_private[32];
    uint8_t ed_public[32];
    const size_t len = signing_bytes(h, d, message);
    if (!len) {
        return false;
    }
    memcpy(scalar, private_key, 32);
    XEdDSA::priv_curve_to_ed_keys(scalar, ed_private, ed_public);
    memcpy(signature, random, 32);
    XEdDSA::sign(signature, ed_private, ed_public, message, len);
    clean(scalar);
    clean(ed_private);
    clean(message);
    return true;
}

/* Reject noncanonical scalars and weak Montgomery keys before converting to
 * Edwards form. The scalar order is RFC 8032; the weak points are those in
 * the verbatim backend's Curve25519::isWeakPoint(). */
static bool canonical_signature(const uint8_t *signature, const uint8_t *key)
{
    static const uint8_t order[32] = {0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7, 0xa2,
        0xde, 0xf9, 0xde, 0x14, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x10};
    bool below_order = false;
    for (int i = 31; i >= 0; i--) {
        if (signature[32 + i] < order[i]) {
            below_order = true;
            break;
        }
        if (signature[32 + i] > order[i]) {
            return false;
        }
    }
    if (!below_order || (key[31] & 0x80)) {
        return false;
    }
    static const uint8_t weak[5][32] = {{0}, {1},
        {0xe0, 0xeb, 0x7a, 0x7c, 0x3b, 0x41, 0xb8, 0xae, 0x16, 0x56, 0xe3, 0xfa, 0xf1, 0x9f, 0xc4, 0x6a, 0xda,
            0x09, 0x8d, 0xeb, 0x9c, 0x32, 0xb1, 0xfd, 0x86, 0x62, 0x05, 0x16, 0x5f, 0x49, 0xb8, 0},
        {0x5f, 0x9c, 0x95, 0xbc, 0xa3, 0x50, 0x8c, 0x24, 0xb1, 0xd0, 0xb1, 0x55, 0x9c, 0x83, 0xef, 0x5b, 0x04,
            0x44, 0x5c, 0xc4, 0x58, 0x1c, 0x8e, 0x86, 0xd8, 0x22, 0x4e, 0xdd, 0xd0, 0x9f, 0x11, 0x57},
        {0xec, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
            0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x7f}};
    for (const auto &point : weak) {
        if (!memcmp(point, key, 32)) {
            return false;
        }
    }
    // p = 2^255 - 19. Only its top nineteen encodings are noncanonical.
    bool top = key[31] == 0x7f;
    for (int i = 1; i < 31; i++) {
        top = top && key[i] == 0xff;
    }
    return !top || key[0] < 0xed;
}

bool mesh_verify(const uint8_t public_key[32], const mesh_header_t *h, const mesh_data_t *d)
{
    if (!public_key || !d || !d->signature || d->signature_len != 64) {
        return false;
    }
    if (!canonical_signature(d->signature, public_key)) {
        return false;
    }
    uint8_t message[34 + MESH_MAX_PAYLOAD_LEN];
    uint8_t ed_public[32];
    const size_t len = signing_bytes(h, d, message);
    if (!len) {
        return false;
    }
    fe u;
    fe one;
    fe minus;
    fe plus;
    fe inverse;
    fe y;
    fe_frombytes(u, public_key);
    fe_1(one);
    fe_sub(minus, u, one);
    fe_add(plus, u, one);
    fe_invert(inverse, plus);
    fe_mul(y, minus, inverse);
    fe_tobytes(ed_public, y);
    ed_public[31] &= 0x7f;
    return XEdDSA::verify(d->signature, ed_public, message, len);
}
