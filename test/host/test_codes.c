/* Host test for `codes`: no hardware, no ESP-IDF, no LVGL.
 * Build+run with test/host/run.sh.
 *
 * The interesting question for an encoder is not "does it run" but "would a
 * scanner read it", and that cannot be answered by comparing our output to our
 * own expectations. It was answered once, properly: every symbol below was
 * rendered and read back by macOS's Vision detector -- an implementation that
 * shares no line with this one -- across all four correction levels, all three
 * modes and seventeen versions.
 *
 * The checksums here LOCK THAT IN somewhere portable. Vision is macOS-only and
 * cannot live in this suite; test/codes/vision-sweep.sh runs it on a Mac. What
 * this file guarantees is that the grid has not changed since the day it was
 * verified, on any machine that can run cc.
 *
 * A checksum test is worth exactly as much as the verification behind it, so
 * the numbers must never be "updated to match" a change. If one moves, either
 * the encoder is wrong or the sweep must be run again and seen to pass.
 */
#include <stdio.h>
#include <string.h>

#include "codes.h"
#include "gf256.h"

static int fails;
#define CHECK(cond, msg)                 \
    do {                                 \
        if (!(cond)) {                   \
            printf("  FAIL: %s\n", msg); \
            fails++;                     \
        }                                \
    } while (0)

static uint32_t grid_hash(const codes_qr_t *q)
{
    uint32_t h = 2166136261u;
    size_t n = ((size_t)q->size * q->size + 7) / 8;
    for (size_t i = 0; i < n; i++) {
        h ^= q->bits[i];
        h *= 16777619u;
    }
    return h;
}

static void expect(const char *text, codes_ecc_t ecc, int ver, int size, uint32_t hash, const char *what)
{
    codes_qr_t q;
    if (!codes_qr_encode(text, ecc, &q)) {
        printf("  FAIL: %s -> refused\n", what);
        fails++;
        return;
    }
    if (q.version != ver || q.size != size || grid_hash(&q) != hash) {
        printf("  FAIL: %s -> v%d s%d 0x%08x, want v%d s%d 0x%08x\n", what, q.version, q.size, grid_hash(&q),
            ver, size, hash);
        fails++;
    }
}

/* --- the field ----------------------------------------------------------- */

static void test_gf(void)
{
    printf("GF(256) and Reed-Solomon\n");

    /* a^255 == a^0 == 1: the field wraps where it should. */
    CHECK(gf_exp(0) == 1, "a^0 is 1");
    CHECK(gf_exp(255) == 1, "a^255 wraps to 1");
    CHECK(gf_mul(0, 123) == 0, "zero absorbs");
    CHECK(gf_mul(1, 123) == 123, "one is the identity");

    /* Multiplication is commutative and 0x02 generates the field: every
     * non-zero byte appears exactly once in the first 255 powers. */
    CHECK(gf_mul(0x53, 0xCA) == gf_mul(0xCA, 0x53), "multiplication commutes");
    int seen[256] = {0};
    for (unsigned i = 0; i < 255; i++) {
        seen[gf_exp(i)]++;
    }
    int once = 0;
    for (int i = 1; i < 256; i++) {
        if (seen[i] == 1) {
            once++;
        }
    }
    CHECK(once == 255, "0x02 generates every non-zero byte exactly once");
    CHECK(seen[0] == 0, "zero is not a power of the generator");

    /* The divisor for one check byte is (x - 1), i.e. the single coefficient 1;
     * with n check bytes the polynomial has n coefficients and the leading term
     * is dropped. */
    uint8_t d1[1];
    gf_rs_divisor(1, d1);
    CHECK(d1[0] == 1, "the one-byte divisor is x - 1");

    /* A message of zeros has check bytes of zeros: nothing to protect. */
    uint8_t zeros[16] = {0}, ecc[10];
    gf_rs_encode(zeros, 16, 10, ecc);
    int nz = 0;
    for (int i = 0; i < 10; i++) {
        if (ecc[i]) {
            nz++;
        }
    }
    CHECK(nz == 0, "zeros need no correction");

    /* And a message that is not zeros does produce check bytes -- the negative
     * control for the line above, which would pass on a function that always
     * returned zeros. */
    uint8_t msg[16];
    for (int i = 0; i < 16; i++) {
        msg[i] = (uint8_t)(i * 17 + 3);
    }
    gf_rs_encode(msg, 16, 10, ecc);
    nz = 0;
    for (int i = 0; i < 10; i++) {
        if (ecc[i]) {
            nz++;
        }
    }
    CHECK(nz > 0, "real data produces real check bytes");
}

/* --- the encoder --------------------------------------------------------- */

static void test_encode(void)
{
    printf("QR symbols, as verified by Vision\n");

    expect("HELLO", CODES_ECC_M, 1, 21, 0x556811cf, "alphanumeric, v1");
    expect("8675309", CODES_ECC_L, 1, 21, 0x9f737fff, "numeric, v1");
    expect("Señales — ñ y acentos", CODES_ECC_Q, 3, 29, 0xaa7c439d, "UTF-8 byte mode");
    expect(
        "Una nota lo bastante larga para empujar esto por encima de la versión "
        "siete, donde aparecen los bloques de versión.",
        CODES_ECC_M, 7, 45, 0x42b3ced7, "v7, where version blocks appear");
    expect("WIFI:T:WPA;S:MiFibra-A3F2;P:contraseña;;", CODES_ECC_M, 3, 29, 0xd18f919a, "a Wi-Fi payload");
    expect("geo:40.416800,-3.703800", CODES_ECC_M, 2, 25, 0x86429f24, "a location");
    expect("MECARD:N:Herrero,Ana;TEL:+34600123456;;", CODES_ECC_H, 5, 37, 0x5d439045,
        "a contact at the densest level");
}

static void test_limits(void)
{
    printf("What it refuses\n");

    codes_qr_t q;
    CHECK(!codes_qr_encode(NULL, CODES_ECC_M, &q), "no text is not a symbol");
    CHECK(!codes_qr_encode("x", CODES_ECC_M, NULL), "nowhere to put it");

    /* Empty is legal: a symbol that says nothing is still a symbol, and it is
     * what an empty note would produce. */
    CHECK(codes_qr_encode("", CODES_ECC_M, &q), "empty text still encodes");

    /* Past the cap it must say no rather than silently truncate -- the whole
     * point of the cap is that the caller gets to tell the user. */
    /* Lowercase on purpose: 'A' is in the alphanumeric alphabet and would be
     * packed at 5.5 bits a character, so a run of them fits in a far smaller
     * version and would not test the cap at all. */
    char big[4000];
    memset(big, 'a', sizeof big - 1);
    big[sizeof big - 1] = '\0';
    CHECK(!codes_qr_encode(big, CODES_ECC_M, &q), "past version 20 it refuses");

    /* And right at the edge it must still fit, or the cap is not where the
     * capacity says it is. */
    size_t cap = codes_qr_capacity(CODES_ECC_L);
    CHECK(cap > 600 && cap < 1000, "the byte capacity is in the expected range");
    char edge[1024];
    memset(edge, 'a', cap);
    edge[cap] = '\0';
    CHECK(codes_qr_encode(edge, CODES_ECC_L, &q), "a full symbol still encodes");
    CHECK(q.version == CODES_MAX_VERSION, "and it uses the largest version");

    /* Reading outside the grid is a light module, not a crash: the drawing code
     * asks about the quiet zone. */
    codes_qr_encode("HELLO", CODES_ECC_M, &q);
    CHECK(!codes_qr_get(&q, -1, 0), "left of the symbol is light");
    CHECK(!codes_qr_get(&q, 0, q.size), "below the symbol is light");
    CHECK(!codes_qr_get(NULL, 0, 0), "no symbol is light");

    /* The three finders are the one thing every QR has in the same places. */
    CHECK(codes_qr_get(&q, 0, 0) && codes_qr_get(&q, 6, 6), "top-left finder");
    CHECK(!codes_qr_get(&q, 7, 0), "and its separator");
    CHECK(codes_qr_get(&q, q.size - 1, 0), "top-right finder");
    CHECK(codes_qr_get(&q, 0, q.size - 1), "bottom-left finder");
}

/* --- the payloads -------------------------------------------------------- */

static void eqs(const char *got, const char *want, const char *what)
{
    if (strcmp(got, want) != 0) {
        printf("  FAIL: %s\n        got  %s\n        want %s\n", what, got, want);
        fails++;
    }
}

static void test_payloads(void)
{
    printf("Payload strings\n");
    char b[256];

    codes_payload_wifi(b, sizeof b, "MiRed", "clave", "WPA", false);
    eqs(b, "WIFI:T:WPA;S:MiRed;P:clave;;", "a plain network");

    codes_payload_wifi(b, sizeof b, "MiRed", NULL, "nopass", false);
    eqs(b, "WIFI:T:nopass;S:MiRed;;", "an open network has no password field");

    codes_payload_wifi(b, sizeof b, "MiRed", "clave", "WPA", true);
    eqs(b, "WIFI:T:WPA;S:MiRed;P:clave;H:true;;", "hidden is stated");

    /* The one that matters: a network called "Bar;Grill" is not hypothetical,
     * and an unescaped semicolon ends the field early on every phone. */
    codes_payload_wifi(b, sizeof b, "Bar;Grill", "a:b\\c", "WPA", false);
    eqs(b, "WIFI:T:WPA;S:Bar\\;Grill;P:a\\:b\\\\c;;", "separators are escaped");

    codes_payload_geo(b, sizeof b, 40.4168, -3.7038);
    eqs(b, "geo:40.416800,-3.703800", "a location");

    codes_payload_geo(b, sizeof b, 0.0, 0.0);
    eqs(b, "geo:0.000000,0.000000", "null island is a place too");

    codes_payload_mecard(b, sizeof b, "Herrero", "Ana", "+34600123456", "ana@meridiano.es", NULL);
    eqs(b, "MECARD:N:Herrero,Ana;TEL:+34600123456;EMAIL:ana@meridiano.es;;",
        "a contact, with the empty field left out");

    codes_payload_mecard(b, sizeof b, "Solo", NULL, NULL, NULL, NULL);
    eqs(b, "MECARD:N:Solo;;", "a name and nothing else");

    /* Truncation has to be visible to the caller, or a symbol scans to half a
     * password and nobody finds out until it does not work. */
    char small[12];
    size_t want = codes_payload_wifi(small, sizeof small, "MiRed", "clave", "WPA", false);
    CHECK(want > sizeof small, "it reports the length it wanted");
    CHECK(strlen(small) < sizeof small, "and still leaves a valid string");
}

int main(void)
{
    printf("codes host tests\n");
    test_gf();
    test_encode();
    test_limits();
    test_payloads();
    if (fails == 0) {
        printf("codes: all pass\n");
    } else {
        printf("codes: %d FAILED\n", fails);
    }
    return fails ? 1 : 0;
}
