#include "mesh_pkc.h"

#include <string.h>

#include "mbedtls/ccm.h"
#include "mbedtls/ecp.h"
#include "mbedtls/sha256.h"

#ifndef MESH_PKC_HOST_TEST
#include "esp_random.h"
#endif

/* ==========================================================================
 * X25519 over mbedTLS's ECP.
 *
 * The trap here is byte order, and it is the reason this is written out rather
 * than called in one line. X25519 keys and scalars are LITTLE-endian octet
 * strings (RFC 7748 §5); mbedTLS mpi reads and writes BIG-endian. Every value
 * crossing that boundary has to be reversed, and a version that forgets still
 * produces a 32-byte result that looks like a key and agrees with nothing.
 * ========================================================================== */

/* mbedTLS refuses to multiply on a Montgomery curve without an RNG: it uses one
 * for BLINDING, a side-channel countermeasure, and passing NULL makes
 * mbedtls_ecp_mul fail rather than skip it. Discovered by the RFC 7748 vectors
 * coming back as uninitialised stack.
 *
 * Nothing this returns reaches the key. Blinding randomises the intermediate
 * representation and the result is identical whatever it produces — which is
 * why the host build's arithmetic sequence is acceptable here and would not be
 * acceptable anywhere else in this file. */
static int rng_cb(void *ctx, unsigned char *out, size_t len)
{
    (void)ctx;
#ifdef MESH_PKC_HOST_TEST
    static uint32_t s = 0x12345678u;
    for (size_t i = 0; i < len; i++) {
        s = s * 1664525u + 1013904223u;
        out[i] = (uint8_t)(s >> 24);
    }
#else
    esp_fill_random(out, len);
#endif
    return 0;
}

static void reverse32(uint8_t out[32], const uint8_t in[32])
{
    for (int i = 0; i < 32; i++) {
        out[i] = in[31 - i];
    }
}

/* RFC 7748 §5: the scalar is clamped before use. Done on our copy, never on the
 * caller's buffer — a stored private key that got clamped in place would still
 * work, which is exactly why the bug would survive. */
static void clamp(uint8_t k[32])
{
    k[0] &= 248;
    k[31] &= 127;
    k[31] |= 64;
}

static bool x25519(uint8_t out[32], const uint8_t scalar_le[32], const uint8_t point_le[32])
{
    bool ok = false;
    mbedtls_ecp_group grp;
    mbedtls_ecp_point P;
    mbedtls_ecp_point R;
    mbedtls_mpi d;

    mbedtls_ecp_group_init(&grp);
    mbedtls_ecp_point_init(&P);
    mbedtls_ecp_point_init(&R);
    mbedtls_mpi_init(&d);

    uint8_t be[32];
    if (mbedtls_ecp_group_load(&grp, MBEDTLS_ECP_DP_CURVE25519) != 0) {
        goto out;
    }

    /* The scalar, clamped then flipped. */
    uint8_t s[32];
    memcpy(s, scalar_le, 32);
    clamp(s);
    reverse32(be, s);
    if (mbedtls_mpi_read_binary(&d, be, 32) != 0) {
        goto out;
    }

    /* The peer's point. Montgomery form is X and Z only; Z = 1 says X is
     * already affine. The high bit of the last octet is masked off because
     * RFC 7748 says to ignore it, and some senders do set it. */
    uint8_t p[32];
    memcpy(p, point_le, 32);
    p[31] &= 127;
    reverse32(be, p);
    if (mbedtls_mpi_read_binary(&P.MBEDTLS_PRIVATE(X), be, 32) != 0) {
        goto out;
    }
    if (mbedtls_mpi_lset(&P.MBEDTLS_PRIVATE(Z), 1) != 0) {
        goto out;
    }

    if (mbedtls_ecp_mul(&grp, &R, &d, &P, rng_cb, NULL) != 0) {
        goto out;
    }

    if (mbedtls_mpi_write_binary(&R.MBEDTLS_PRIVATE(X), be, 32) != 0) {
        goto out;
    }
    reverse32(out, be);
    ok = true;

out:
    mbedtls_mpi_free(&d);
    mbedtls_ecp_point_free(&R);
    mbedtls_ecp_point_free(&P);
    mbedtls_ecp_group_free(&grp);
    return ok;
}

/* The base point, 9, as a little-endian octet string. */
static const uint8_t X25519_BASE[32] = {9};

bool mesh_pkc_public(const uint8_t priv[MESH_PKC_KEY_LEN], uint8_t pub[MESH_PKC_KEY_LEN])
{
    if (priv == NULL || pub == NULL) {
        return false;
    }
    return x25519(pub, priv, X25519_BASE);
}

bool mesh_pkc_keypair(uint8_t priv[MESH_PKC_KEY_LEN], uint8_t pub[MESH_PKC_KEY_LEN])
{
    if (priv == NULL || pub == NULL) {
        return false;
    }
#ifdef MESH_PKC_HOST_TEST
    /* The host build has no hardware RNG. Tests supply their own keys and never
     * call this, so failing loudly beats inventing entropy that looks real. */
    return false;
#else
    esp_fill_random(priv, MESH_PKC_KEY_LEN);
    return mesh_pkc_public(priv, pub);
#endif
}

bool mesh_pkc_shared(const uint8_t priv[MESH_PKC_KEY_LEN], const uint8_t remote_pub[MESH_PKC_KEY_LEN],
    uint8_t out[MESH_PKC_KEY_LEN])
{
    if (priv == NULL || remote_pub == NULL || out == NULL) {
        return false;
    }

    uint8_t shared[32];
    if (!x25519(shared, priv, remote_pub)) {
        return false;
    }

    /* All-zero output means the peer sent a low-order point and the shared
     * secret is degenerate — a known X25519 attack, and RFC 7748 §6.1 says to
     * treat it as an error rather than proceed. */
    uint8_t any = 0;
    for (int i = 0; i < 32; i++) {
        any = (uint8_t)(any | shared[i]);
    }
    if (any == 0) {
        memset(shared, 0, sizeof shared);
        return false;
    }

    /* The HASH is the key, never the raw point. */
    const int rc = mbedtls_sha256(shared, sizeof shared, out, 0);
    memset(shared, 0, sizeof shared);
    return rc == 0;
}

/* ==========================================================================
 * The nonce. See the header for why it looks like this.
 * ========================================================================== */
void mesh_pkc_nonce(uint32_t from_node, uint64_t packet_id, uint32_t extra, uint8_t out[MESH_PKC_NONCE_LEN])
{
    if (out == NULL) {
        return;
    }

    uint8_t buf[16];
    memset(buf, 0, sizeof buf);

    for (int i = 0; i < 8; i++) {
        buf[i] = (uint8_t)(packet_id >> (8 * i));
    }
    /* Offset 8, and INSIDE the thirteen bytes the cipher is handed: the nonce
     * is not eight long, and leaving this out of the cipher decodes nothing. */
    for (int i = 0; i < 4; i++) {
        buf[8 + i] = (uint8_t)(from_node >> (8 * i));
    }
    /* Offset 4, ON TOP of the packet id's high half, and only when non-zero.
     * That is the part nobody would guess. */
    if (extra != 0) {
        for (int i = 0; i < 4; i++) {
            buf[4 + i] = (uint8_t)(extra >> (8 * i));
        }
    }

    memcpy(out, buf, MESH_PKC_NONCE_LEN);
}

/* ==========================================================================
 * AES-CCM
 * ========================================================================== */
size_t mesh_pkc_encrypt(const uint8_t key[MESH_PKC_KEY_LEN], uint32_t from_node, uint64_t packet_id,
    uint32_t extra, const uint8_t *in, size_t len, uint8_t *out, size_t cap)
{
    if (key == NULL || out == NULL || (len > 0 && in == NULL)) {
        return 0;
    }
    if (cap < len + MESH_PKC_OVERHEAD) {
        return 0;
    }

    uint8_t nonce[MESH_PKC_NONCE_LEN];
    mesh_pkc_nonce(from_node, packet_id, extra, nonce);

    mbedtls_ccm_context ctx;
    mbedtls_ccm_init(&ctx);
    size_t written = 0;

    if (mbedtls_ccm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key, MESH_PKC_KEY_LEN * 8) == 0 &&
        mbedtls_ccm_encrypt_and_tag(&ctx, len, nonce, sizeof nonce, NULL, 0, /* no associated data */
            in, out, out + len, MESH_PKC_TAG_LEN) == 0) {
        /* Trailer: tag then the extra nonce, so the receiver can rebuild the
         * nonce it was never told. */
        for (int i = 0; i < 4; i++) {
            out[len + MESH_PKC_TAG_LEN + i] = (uint8_t)(extra >> (8 * i));
        }
        written = len + MESH_PKC_OVERHEAD;
    }
    mbedtls_ccm_free(&ctx);
    return written;
}

size_t mesh_pkc_decrypt(const uint8_t key[MESH_PKC_KEY_LEN], uint32_t from_node, uint64_t packet_id,
    const uint8_t *in, size_t len, uint8_t *out, size_t cap)
{
    if (key == NULL || in == NULL || out == NULL) {
        return 0;
    }
    /* Shorter than the trailer is not a truncated message, it is not one of
     * ours at all — and reading a trailer out of it would read off the end. */
    if (len < MESH_PKC_OVERHEAD) {
        return 0;
    }

    const size_t body = len - MESH_PKC_OVERHEAD;
    if (cap < body) {
        return 0;
    }

    const uint8_t *tag = in + body;
    const uint8_t *extra = tag + MESH_PKC_TAG_LEN;
    uint32_t e = 0;
    for (int i = 0; i < 4; i++) {
        e |= (uint32_t)extra[i] << (8 * i);
    }

    uint8_t nonce[MESH_PKC_NONCE_LEN];
    mesh_pkc_nonce(from_node, packet_id, e, nonce);

    mbedtls_ccm_context ctx;
    mbedtls_ccm_init(&ctx);
    size_t written = 0;

    if (mbedtls_ccm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key, MESH_PKC_KEY_LEN * 8) == 0 &&
        mbedtls_ccm_auth_decrypt(&ctx, body, nonce, sizeof nonce, NULL, 0, in, out, tag, MESH_PKC_TAG_LEN) ==
            0) {
        written = body;
    } else {
        /* A failed tag means this was not for us, or it was tampered with, and
         * the two are indistinguishable by design. Scrub rather than hand back
         * a buffer of plausible-looking rubbish. */
        memset(out, 0, body);
    }
    mbedtls_ccm_free(&ctx);
    return written;
}
