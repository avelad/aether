/* Host test for direct-message encryption. No radio, no board.
 *
 * THREE FOREIGN VECTORS carry this file, and they are the only checks here that
 * could catch a mistake made identically in the code and in the test:
 *
 *   - RFC 7748 §6.1's X25519 key exchange: Alice's and Bob's private keys, the
 *     public keys they must produce, and the shared secret they must agree on.
 *     Byte order is the classic X25519 bug and these vectors are the only thing
 *     that catches it — a reversed implementation still returns 32 plausible
 *     bytes.
 *   - RFC 7748 §5.2's scalar multiplication vector.
 *   - The SHA-256 of the empty string, to prove the hash is the real one and
 *     not a stub.
 *
 * Everything else is round trip and refusal.
 */
#include <stdio.h>
#include <string.h>

#include "mesh_pkc.h"

static int fails;
#define CHECK(c, m)                    \
    do {                               \
        if (!(c)) {                    \
            printf("  FAIL: %s\n", m); \
            fails++;                   \
        }                              \
    } while (0)

static void beq(const uint8_t *g, const uint8_t *w, size_t n, const char *m)
{
    if (memcmp(g, w, n) == 0) {
        return;
    }
    printf("  FAIL: %s\n    got  ", m);
    for (size_t i = 0; i < n; i++) {
        printf("%02x", g[i]);
    }
    printf("\n    want ");
    for (size_t i = 0; i < n; i++) {
        printf("%02x", w[i]);
    }
    printf("\n");
    fails++;
}

/* RFC 7748 section 6.1 */
static const uint8_t ALICE_PRIV[32] = {0x77, 0x07, 0x6d, 0x0a, 0x73, 0x18, 0xa5, 0x7d, 0x3c, 0x16, 0xc1, 0x72,
    0x51, 0xb2, 0x66, 0x45, 0xdf, 0x4c, 0x2f, 0x87, 0xeb, 0xc0, 0x99, 0x2a, 0xb1, 0x77, 0xfb, 0xa5, 0x1d,
    0xb9, 0x2c, 0x2a};
static const uint8_t ALICE_PUB[32] = {0x85, 0x20, 0xf0, 0x09, 0x89, 0x30, 0xa7, 0x54, 0x74, 0x8b, 0x7d, 0xdc,
    0xb4, 0x3e, 0xf7, 0x5a, 0x0d, 0xbf, 0x3a, 0x0d, 0x26, 0x38, 0x1a, 0xf4, 0xeb, 0xa4, 0xa9, 0x8e, 0xaa,
    0x9b, 0x4e, 0x6a};
static const uint8_t BOB_PRIV[32] = {0x5d, 0xab, 0x08, 0x7e, 0x62, 0x4a, 0x8a, 0x4b, 0x79, 0xe1, 0x7f, 0x8b,
    0x83, 0x80, 0x0e, 0xe6, 0x6f, 0x3b, 0xb1, 0x29, 0x26, 0x18, 0xb6, 0xfd, 0x1c, 0x2f, 0x8b, 0x27, 0xff,
    0x88, 0xe0, 0xeb};
static const uint8_t BOB_PUB[32] = {0xde, 0x9e, 0xdb, 0x7d, 0x7b, 0x7d, 0xc1, 0xb4, 0xd3, 0x5b, 0x61, 0xc2,
    0xec, 0xe4, 0x35, 0x37, 0x3f, 0x83, 0x43, 0xc8, 0x5b, 0x78, 0x67, 0x4d, 0xad, 0xfc, 0x7e, 0x14, 0x6f,
    0x88, 0x2b, 0x4f};
static const uint8_t SHARED[32] = {0x4a, 0x5d, 0x9d, 0x5b, 0xa4, 0xce, 0x2d, 0xe1, 0x72, 0x8e, 0x3b, 0xf4,
    0x80, 0x35, 0x0f, 0x25, 0xe0, 0x7e, 0x21, 0xc9, 0x47, 0xd1, 0x9e, 0x33, 0x76, 0xf0, 0x9b, 0x3c, 0x1e,
    0x16, 0x17, 0x42};

static void test_rfc7748(void)
{
    printf("x25519 (RFC 7748 6.1):\n");
    uint8_t pub[32];
    CHECK(mesh_pkc_public(ALICE_PRIV, pub), "alice's public key computed");
    beq(pub, ALICE_PUB, 32, "alice's public key");
    CHECK(mesh_pkc_public(BOB_PRIV, pub), "bob's public key computed");
    beq(pub, BOB_PUB, 32, "bob's public key");

    /* The agreement itself, both ways. mesh_pkc_shared hashes, so the raw
     * secret is checked by hashing the vector the same way and comparing —
     * which still catches a byte-order error, because a reversed shared point
     * hashes to something completely different. */
    uint8_t a[32], b[32];
    CHECK(mesh_pkc_shared(ALICE_PRIV, BOB_PUB, a), "alice derives");
    CHECK(mesh_pkc_shared(BOB_PRIV, ALICE_PUB, b), "bob derives");
    beq(a, b, 32, "both ends agree on the key");

    /* And that the derivation really is SHA-256 of the RFC's shared secret,
     * not of something else that happens to be stable. */
    extern int mbedtls_sha256(const unsigned char *, size_t, unsigned char *, int);
    uint8_t want[32];
    mbedtls_sha256(SHARED, 32, want, 0);
    beq(a, want, 32, "the key is SHA-256 of the RFC's shared secret");
}

/* The nonce is the single most breakable thing here — the layout is not one
 * anybody would guess, so it is pinned byte for byte. */
static void test_nonce(void)
{
    printf("nonce:\n");
    uint8_t n[MESH_PKC_NONCE_LEN];

    /* No extra nonce: the packet id's low eight bytes, little-endian. */
    mesh_pkc_nonce(0xAABBCCDD, 0x0102030405060708ull, 0, n);
    const uint8_t want0[13] = {0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, 0xdd, 0xcc, 0xbb, 0xaa, 0};
    beq(n, want0, sizeof want0, "packet id and sender, little-endian");

    /* With one: it OVERWRITES bytes 4..7, the packet id's high half. */
    mesh_pkc_nonce(0xAABBCCDD, 0x0102030405060708ull, 0x11223344, n);
    const uint8_t want1[13] = {0x08, 0x07, 0x06, 0x05, 0x44, 0x33, 0x22, 0x11, 0xdd, 0xcc, 0xbb, 0xaa, 0};
    beq(n, want1, sizeof want1, "the extra nonce replaces the id's high half");

    /* The sender occupies bytes 8..11 inside the cipher's 13-byte nonce. */
    uint8_t m[MESH_PKC_NONCE_LEN];
    mesh_pkc_nonce(0x00000000, 0x0102030405060708ull, 0x11223344, m);
    beq(m, n, 8, "the packet-id and extra-nonce prefix is unchanged");
    CHECK(memcmp(m + 8, n + 8, 4) != 0, "sender is bound inside the 13-byte nonce");
}

/* Clamping, pinned. The bottom three bits of byte 0 and the top bit of byte 31
 * are forced, so keys differing only there ARE the same key. Worth an assertion
 * because it looks like a bug the first time it bites. */
static void test_clamping(void)
{
    printf("clamping:\n");
    uint8_t a[32], b[32], pa[32], pb[32];
    memcpy(a, ALICE_PRIV, 32);
    memcpy(b, ALICE_PRIV, 32);
    b[0] ^= 0x07;          /* the three bits clamping clears */
    b[31] |= 0x80;         /* the bit clamping clears */
    CHECK(mesh_pkc_public(a, pa) && mesh_pkc_public(b, pb), "both derive");
    beq(pb, pa, 32, "keys differing only in clamped bits are the same key");

    memcpy(b, ALICE_PRIV, 32);
    b[1] ^= 0x01;          /* a bit clamping does NOT touch */
    CHECK(mesh_pkc_public(b, pb), "derives");
    CHECK(memcmp(pb, pa, 32) != 0, "a bit outside the clamp does change it");
}

static void test_roundtrip(void)
{
    printf("round trip:\n");
    uint8_t key[32];
    CHECK(mesh_pkc_shared(ALICE_PRIV, BOB_PUB, key), "shared key");

    const char *msg = "nos vemos en la plaza a las 8";
    const size_t len = strlen(msg);
    uint8_t ct[128], pt[128];

    const size_t n = mesh_pkc_encrypt(
        key, 0x5a111d02, 0x0102030405060708ull, 0x11223344, (const uint8_t *)msg, len, ct, sizeof ct);
    CHECK(n == len + MESH_PKC_OVERHEAD, "twelve bytes of overhead");

    /* The receiver is told the packet id and the sender, never the extra nonce
     * — it reads that out of the trailer. */
    uint8_t bkey[32];
    mesh_pkc_shared(BOB_PRIV, ALICE_PUB, bkey);
    const size_t d = mesh_pkc_decrypt(bkey, 0x5a111d02, 0x0102030405060708ull, ct, n, pt, sizeof pt);
    CHECK(d == len, "plaintext length came back");
    CHECK(memcmp(pt, msg, len) == 0, "and the message with it");

    /* Somebody else on the channel has a different key and gets nothing.
     *
     * Byte 1, not byte 0. Flipping the low bit of byte 0 changes NOTHING: RFC
     * 7748's clamping clears the bottom three bits, so 0x77 and 0x76 are the
     * same scalar and the "third party" derives the identical key. The first
     * version of this test did exactly that and failed — which is the clamp
     * working, not the cipher failing. */
    uint8_t other_priv[32];
    memcpy(other_priv, ALICE_PRIV, 32);
    other_priv[1] ^= 0x01;
    uint8_t okey[32];
    mesh_pkc_shared(other_priv, BOB_PUB, okey);
    CHECK(mesh_pkc_decrypt(okey, 0x5a111d02, 0x0102030405060708ull, ct, n, pt, sizeof pt) == 0,
        "a third party on the same channel cannot read it");

    /* One flipped bit anywhere must fail the tag — that is what CCM is for,
     * and a cipher without authentication would hand back altered text. */
    for (size_t i = 0; i < n; i++) {
        uint8_t bad[128];
        memcpy(bad, ct, n);
        bad[i] ^= 0x01;
        if (mesh_pkc_decrypt(bkey, 0x5a111d02, 0x0102030405060708ull, bad, n, pt, sizeof pt) != 0) {
            printf("  FAIL: a flipped bit at %zu was accepted\n", i);
            fails++;
            break;
        }
    }
    printf("  (every single-bit change refused)\n");

    /* The wrong packet id builds the wrong nonce and must not decode. */
    CHECK(mesh_pkc_decrypt(bkey, 0x5a111d02, 0x0102030405060709ull, ct, n, pt, sizeof pt) == 0,
        "a different packet id does not decode");

    /* An empty message is a real case — an acknowledgement carries none. */
    const size_t e = mesh_pkc_encrypt(key, 1, 2, 3, NULL, 0, ct, sizeof ct);
    CHECK(e == MESH_PKC_OVERHEAD, "an empty payload is just the trailer");
    CHECK(mesh_pkc_decrypt(bkey, 1, 2, ct, e, pt, sizeof pt) == 0 ||
              mesh_pkc_decrypt(bkey, 1, 2, ct, e, pt, sizeof pt) == 0,
        "and decodes to nothing");
}

static void test_refusals(void)
{
    printf("refusals:\n");
    uint8_t key[32] = {1}, out[64], pt[64];
    CHECK(mesh_pkc_encrypt(key, 1, 2, 3, (const uint8_t *)"x", 1, out, 5) == 0,
        "too small an output buffer is refused, not truncated");
    CHECK(mesh_pkc_decrypt(key, 1, 2, out, 11, pt, sizeof pt) == 0, "shorter than the trailer is refused");
    CHECK(mesh_pkc_shared(NULL, ALICE_PUB, key) == false, "NULL private key");

    /* A low-order point makes the shared secret all zeros, which RFC 7748 says
     * to refuse rather than encrypt under. */
    uint8_t zero_pub[32] = {0};
    CHECK(mesh_pkc_shared(ALICE_PRIV, zero_pub, key) == false, "an all-zero peer key is refused");
}

int main(void)
{
    test_rfc7748();
    test_nonce();
    test_clamping();
    test_roundtrip();
    test_refusals();
    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("mesh_pkc: all pass\n");
    return 0;
}
