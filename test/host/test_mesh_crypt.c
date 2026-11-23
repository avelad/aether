/*
 * AES-CTR, the channel cipher.
 *
 * Split from test_meshtastic.c because this one links mbedTLS — the very same
 * aes.c the firmware compiles, taken from the ESP-IDF checkout, so the host is
 * exercising the device's implementation and not a lookalike.
 *
 * The anchor is NIST SP 800-38A, appendix F.5.1 (CTR-AES128.Encrypt). Using a
 * published vector rather than our own round trip is the whole point: counter
 * mode is symmetric, so encrypt-then-decrypt returns the plaintext even if the
 * counter block is built wrongly, the key is scheduled wrongly, or the whole
 * thing is a no-op. A round-trip test here would pass on a broken cipher.
 */
#include <stdio.h>
#include <string.h>

#include "mesh_crypt.h"
#include "mesh_crypto.h"

static int fails;

#define CHECK(cond, ...)                                  \
    do {                                                  \
        if (!(cond)) {                                    \
            printf("  FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                          \
            printf("\n");                                 \
            fails++;                                      \
        }                                                 \
    } while (0)

static void hexdump(const char *label, const uint8_t *b, size_t n)
{
    printf("    %s", label);
    for (size_t i = 0; i < n; i++) {
        printf("%02x", b[i]);
    }
    printf("\n");
}

/* NIST SP 800-38A F.5.1 — CTR-AES128.Encrypt, first two blocks. */
static void test_nist_vector(void)
{
    printf("cipher: NIST SP 800-38A F.5.1, AES-128-CTR\n");

    const uint8_t key[16] = {
        0x2b,
        0x7e,
        0x15,
        0x16,
        0x28,
        0xae,
        0xd2,
        0xa6,
        0xab,
        0xf7,
        0x15,
        0x88,
        0x09,
        0xcf,
        0x4f,
        0x3c,
    };
    /* The initial counter block. In Meshtastic this slot holds our nonce, which
     * is what ties this vector to the real thing: if mesh_crypt_ctr used the
     * nonce as anything other than the initial counter, this fails. */
    const uint8_t ctr0[16] = {
        0xf0,
        0xf1,
        0xf2,
        0xf3,
        0xf4,
        0xf5,
        0xf6,
        0xf7,
        0xf8,
        0xf9,
        0xfa,
        0xfb,
        0xfc,
        0xfd,
        0xfe,
        0xff,
    };
    uint8_t buf[32] = {
        0x6b,
        0xc1,
        0xbe,
        0xe2,
        0x2e,
        0x40,
        0x9f,
        0x96,
        0xe9,
        0x3d,
        0x7e,
        0x11,
        0x73,
        0x93,
        0x17,
        0x2a,
        0xae,
        0x2d,
        0x8a,
        0x57,
        0x1e,
        0x03,
        0xac,
        0x9c,
        0x9e,
        0xb7,
        0x6f,
        0xac,
        0x45,
        0xaf,
        0x8e,
        0x51,
    };
    const uint8_t want[32] = {
        0x87,
        0x4d,
        0x61,
        0x91,
        0xb6,
        0x20,
        0xe3,
        0x26,
        0x1b,
        0xef,
        0x68,
        0x64,
        0x99,
        0x0d,
        0xb6,
        0xce,
        0x98,
        0x06,
        0xf6,
        0x6b,
        0x79,
        0x70,
        0xfd,
        0xff,
        0x86,
        0x17,
        0x18,
        0x7b,
        0xb9,
        0xff,
        0xfd,
        0xff,
    };

    CHECK(mesh_crypt_ctr(key, sizeof key, ctr0, buf, sizeof buf), "the cipher refused a valid call");
    if (memcmp(buf, want, sizeof want) != 0) {
        CHECK(0, "ciphertext does not match the published NIST vector");
        hexdump("got:  ", buf, sizeof buf);
        hexdump("want: ", want, sizeof want);
    }

    /* And back — symmetric, so the same call undoes it. */
    mesh_crypt_ctr(key, sizeof key, ctr0, buf, sizeof buf);
    CHECK(buf[0] == 0x6b && buf[31] == 0x51, "decrypt did not restore the plaintext");
}

/* Crossing a block boundary at a length that is not a multiple of 16 is where a
 * mishandled nc_off shows up: the second block starts from the wrong offset and
 * only the tail is wrong, which is easy to miss by eye. */
static void test_partial_block(void)
{
    printf("cipher: a length that is not a whole number of blocks\n");

    const uint8_t key[16] = {
        0x2b,
        0x7e,
        0x15,
        0x16,
        0x28,
        0xae,
        0xd2,
        0xa6,
        0xab,
        0xf7,
        0x15,
        0x88,
        0x09,
        0xcf,
        0x4f,
        0x3c,
    };
    const uint8_t ctr0[16] = {
        0xf0,
        0xf1,
        0xf2,
        0xf3,
        0xf4,
        0xf5,
        0xf6,
        0xf7,
        0xf8,
        0xf9,
        0xfa,
        0xfb,
        0xfc,
        0xfd,
        0xfe,
        0xff,
    };

    /* 20 bytes of the NIST plaintext must give the first 20 bytes of the NIST
     * ciphertext -- the keystream does not care where we stop. */
    uint8_t buf[20] = {
        0x6b,
        0xc1,
        0xbe,
        0xe2,
        0x2e,
        0x40,
        0x9f,
        0x96,
        0xe9,
        0x3d,
        0x7e,
        0x11,
        0x73,
        0x93,
        0x17,
        0x2a,
        0xae,
        0x2d,
        0x8a,
        0x57,
    };
    const uint8_t want[20] = {
        0x87,
        0x4d,
        0x61,
        0x91,
        0xb6,
        0x20,
        0xe3,
        0x26,
        0x1b,
        0xef,
        0x68,
        0x64,
        0x99,
        0x0d,
        0xb6,
        0xce,
        0x98,
        0x06,
        0xf6,
        0x6b,
    };
    mesh_crypt_ctr(key, sizeof key, ctr0, buf, sizeof buf);
    if (memcmp(buf, want, sizeof want) != 0) {
        CHECK(0, "a 20-byte payload diverges from the same vector's first 20 bytes");
        hexdump("got:  ", buf, sizeof buf);
        hexdump("want: ", want, sizeof want);
    }
}

static void test_edges(void)
{
    printf("cipher: clear-text channels and bad arguments\n");

    uint8_t nonce[MESH_NONCE_LEN];
    mesh_nonce(0x12345678u, 0xABCDu, nonce);
    uint8_t data[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    const uint8_t before[8] = {1, 2, 3, 4, 5, 6, 7, 8};

    /* An unencrypted channel is a setting, not an error, and must not scramble
     * the payload on its way past. */
    CHECK(mesh_crypt_ctr(NULL, 0, nonce, data, sizeof data),
        "a zero-length key must succeed, meaning 'no encryption'");
    CHECK(memcmp(data, before, sizeof data) == 0, "a clear-text channel altered the payload");

    uint8_t k24[24] = {0};
    CHECK(!mesh_crypt_ctr(k24, 24, nonce, data, sizeof data),
        "a 24-byte key is neither AES-128 nor AES-256 and must be refused");
    CHECK(memcmp(data, before, sizeof data) == 0, "a refused call still touched the payload");

    CHECK(mesh_crypt_ctr(k24, 0, nonce, data, 0), "zero length is a no-op, not a failure");
}

/* The end-to-end shape: a real channel key, a real nonce, a real payload. */
static void test_channel_round_trip(void)
{
    printf("cipher: a default-channel payload, end to end\n");

    uint8_t key[MESH_KEY_MAX];
    const uint8_t psk[] = {0x01};                 /* "AQ==" */
    int klen = mesh_key_expand(psk, 1, key);
    CHECK(klen == 16, "the default PSK should expand to AES-128");

    uint8_t nonce[MESH_NONCE_LEN];
    mesh_nonce(0x336A1B2Cu, 0x11223344u, nonce);

    const char *msg = "Estoy en el refugio, todo bien";
    uint8_t buf[64];
    size_t n = strlen(msg);
    memcpy(buf, msg, n);

    CHECK(mesh_crypt_ctr(key, (size_t)klen, nonce, buf, n), "encrypt failed");
    CHECK(memcmp(buf, msg, n) != 0, "the payload came out unencrypted");

    mesh_crypt_ctr(key, (size_t)klen, nonce, buf, n);
    CHECK(memcmp(buf, msg, n) == 0, "the message did not survive the round trip");

    /* The nonce is (packet id, sender). A different packet id must give a
     * different keystream — if it did not, two messages from one node would
     * XOR to reveal the key, which is the classic CTR failure. */
    uint8_t nonce2[MESH_NONCE_LEN];
    mesh_nonce(0x336A1B2Cu, 0x11223345u, nonce2);
    uint8_t a[32], b[32];
    memcpy(a, msg, 32 > n ? n : 32);
    memcpy(b, msg, 32 > n ? n : 32);
    mesh_crypt_ctr(key, (size_t)klen, nonce, a, 32);
    mesh_crypt_ctr(key, (size_t)klen, nonce2, b, 32);
    CHECK(memcmp(a, b, 32) != 0, "two packet ids produced the SAME keystream — nonce reuse");
}

/* Who can read a channel, from its stored PSK. The default key is written out
 * here from Meshtastic's published "1PG7OiApB1nwvP+rz05pAQ==" rather than read
 * from MESH_DEFAULT_PSK, so a wrong constant cannot vouch for itself. */
static void test_psk_kind(void)
{
    static const uint8_t published[16] = {
        0xd4,
        0xf1,
        0xbb,
        0x3a,
        0x20,
        0x29,
        0x07,
        0x59,
        0xf0,
        0xbc,
        0xff,
        0xab,
        0xcf,
        0x4e,
        0x69,
        0x01,
    };
    uint8_t variant[16];
    memcpy(variant, published, 16);
    variant[15] = 0x02;                          /* what "Ag==" expands to */
    const uint8_t aq = 0x01, ag = 0x02, zero = 0x00;
    const uint8_t three[3] = {1, 2, 3};
    uint8_t letters[16], fill42[32], odd24[24];
    memcpy(letters, "ABCDEFGHIJKLMNOP", 16);     /* the UI test's invitation key */
    memset(fill42, 0x42, sizeof fill42);
    memset(odd24, 0x77, sizeof odd24);

    CHECK(mesh_psk_kind(NULL, 0) == MESH_PSK_NONE, "an empty PSK is clear text");
    CHECK(mesh_psk_kind(&zero, 1) == MESH_PSK_NONE, "index 0 is clear text");
    CHECK(mesh_psk_kind(&aq, 1) == MESH_PSK_KNOWN, "AQ== is the published key");
    CHECK(mesh_psk_kind(&ag, 1) == MESH_PSK_KNOWN, "Ag== is a published variant");
    CHECK(mesh_psk_kind(published, 16) == MESH_PSK_KNOWN, "the default key spelled out");
    CHECK(mesh_psk_kind(variant, 16) == MESH_PSK_KNOWN, "a variant spelled out");
    CHECK(mesh_psk_kind(three, 3) == MESH_PSK_WEAK, "3 bytes padded with zeros is weak");
    CHECK(mesh_psk_kind(odd24, 24) == MESH_PSK_WEAK, "24 bytes is neither size");
    CHECK(mesh_psk_kind(letters, 16) == MESH_PSK_AES128, "16 private bytes");
    CHECK(mesh_psk_kind(fill42, 32) == MESH_PSK_AES256, "32 private bytes");
}

int main(void)
{
    printf("mesh_crypt: AES-CTR against a published vector\n");
    test_nist_vector();
    test_partial_block();
    test_edges();
    test_channel_round_trip();
    test_psk_kind();

    if (fails) {
        printf("mesh_crypt: %d FAILED\n", fails);
        return 1;
    }
    printf("mesh_crypt: all checks passed\n");
    return 0;
}
