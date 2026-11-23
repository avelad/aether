/* The LR2021's on-chip ADS-B filter (components/board/pram/adsb_chip.h)
 * against the P4's decoder (components/adsb, adsb_from_chips) with every
 * address known: whatever the decoder can accept must pass the chip, or the
 * chip loses frames. The frames are "The 1090 MHz Riddle"'s published
 * examples and frames built here with the decoder's own parity, at every
 * offset the decoder searches, with ambiguous chips and with noise. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "adsb.h"
#include "adsb_chip.h"

static int failures;
#define CHECK(c, ...)                                   \
    do {                                                \
        if (!(c)) {                                     \
            failures++;                                 \
            printf("FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                        \
            printf("\n");                               \
        }                                               \
    } while (0)

static unsigned long long rng = 0x9E3779B97F4A7C15ull;
static uint32_t rnd(void)
{
    rng = rng * 6364136223846793005ull + 1442695040888963407ull;
    return (uint32_t)(rng >> 33);
}

static bool any_known(void *ctx, uint32_t icao)
{
    (void)ctx;
    (void)icao;
    return true;
}

static bool host_accepts(const uint8_t *chips)
{
    adsb_frame_t f;
    uint32_t icao;
    return adsb_from_chips(chips, ADSB_CHIP_BYTES, 0, any_known, NULL, &f, &icao, NULL);
}

static void set_chip(uint8_t *c, int i, int v)
{
    if (v) {
        c[i >> 3] |= (uint8_t)(0x80u >> (i & 7));
    } else {
        c[i >> 3] &= (uint8_t)~(0x80u >> (i & 7));
    }
}

/* `bits` of `msg` as PPM chips from chip `off`, noise around them, and
 * `namb` bit positions made ambiguous (both chips equal). */
static void build(uint8_t *c, const uint8_t *msg, int bits, int off, int namb)
{
    for (int i = 0; i < ADSB_CHIP_BYTES; i++) {
        c[i] = (uint8_t)rnd();
    }
    for (int i = 0; i < bits; i++) {
        const int b = (msg[i >> 3] >> (7 - (i & 7))) & 1;
        set_chip(c, off + 2 * i, b);
        set_chip(c, off + 2 * i + 1, !b);
    }
    for (int k = 0; k < namb; k++) {
        const int i = 8 + (int)(rnd() % (unsigned)(bits - 8));  /* past the DF field */
        const int v = (int)(rnd() & 1);
        set_chip(c, off + 2 * i, v);
        set_chip(c, off + 2 * i + 1, v);
    }
}

static int hex(const char *s, uint8_t *out)
{
    int n = 0;
    for (; s[0] && s[1]; s += 2) {
        unsigned v;
        sscanf(s, "%2x", &v);
        out[n++] = (uint8_t)v;
    }
    return n * 8;
}

/* A frame with the decoder's parity: the last 24 bits make the CRC over the
 * whole frame `ap` (0 for self-checking DFs, an address otherwise). */
static int make(uint8_t df, uint32_t ap, uint8_t *m)
{
    const int bits = adsb_df_bits(df);
    for (int i = 0; i < bits / 8; i++) {
        m[i] = (uint8_t)rnd();
    }
    m[0] = (uint8_t)((df << 3) | (m[0] & 7));
    m[bits / 8 - 3] = m[bits / 8 - 2] = m[bits / 8 - 1] = 0;
    const uint32_t p = adsb_crc(m, bits) ^ ap;
    m[bits / 8 - 3] = (uint8_t)(p >> 16);
    m[bits / 8 - 2] = (uint8_t)(p >> 8);
    m[bits / 8 - 1] = (uint8_t)p;
    return bits;
}

/* Every packet the decoder accepts passes the chip: the one property that
 * matters. Counts kept for the report. */
static int passed, accepted;
static void judge(const uint8_t *c, const char *what)
{
    const bool host = host_accepts(c);
    const int chip = adsb_chip_plausible(c);
    accepted += host;
    passed += chip;
    if (host && !chip) {
        CHECK(0, "%s: the decoder accepts it, the chip dropped it", what);
    }
}

static void test_riddle(void)
{
    /* "The 1090 MHz Riddle": identification (KLM1023), airborne position,
     * airborne velocity. */
    static const char *const v[] = {
        "8D4840D6202CC371C32CE0576098",
        "8D40621D58C382D690C8AC2863A7",
        "8D485020994409940838175B284F",
    };
    for (int k = 0; k < 3; k++) {
        uint8_t m[14], c[ADSB_CHIP_BYTES];
        const int bits = hex(v[k], m);
        CHECK(adsb_crc(m, bits) == 0, "vector %d parity", k);
        for (int off = 0; off + 2 * bits <= ADSB_CHIP_BYTES * 8; off++) {
            build(c, m, bits, off, 0);
            CHECK(host_accepts(c), "vector %d at offset %d: the decoder refuses it", k, off);
            CHECK(adsb_chip_plausible(c), "vector %d at offset %d: the chip drops it", k, off);
        }
    }
}

static void test_built(void)
{
    static const uint8_t dfs[] = {0, 4, 5, 11, 16, 17, 18, 20, 21};
    char what[64];
    for (int n = 0; n < 4000; n++) {
        const uint8_t df = dfs[n % sizeof dfs];
        const uint32_t ap = (df == 17 || df == 18) ? 0 : df == 11 ? (rnd() & 0x7F) : (rnd() & 0xFFFFFF) | 1;
        uint8_t m[14], c[ADSB_CHIP_BYTES];
        const int bits = make(df, ap, m);
        const int off = (int)(rnd() % (unsigned)(ADSB_CHIP_BYTES * 8 - 2 * bits + 1));
        const int namb = (int)(rnd() % 4);                 /* 3: neither may take it */
        build(c, m, bits, off, namb);
        snprintf(what, sizeof what, "DF%u at %d, %d ambiguous", df, off, namb);
        judge(c, what);
        if (namb < 3 && !host_accepts(c) && namb == 0) {
            CHECK(0, "%s: the decoder should take a clean frame", what);
        }
    }
}

static void test_noise(void)
{
    uint8_t c[ADSB_CHIP_BYTES];
    passed = accepted = 0;
    const int n = 200000;
    for (int k = 0; k < n; k++) {
        for (int i = 0; i < ADSB_CHIP_BYTES; i++) {
            c[i] = (uint8_t)rnd();
        }
        judge(c, "noise");
    }
    printf("adsb chip: noise passes %d of %d (the decoder accepts %d)\n", passed, n, accepted);
    CHECK(passed < n / 1000, "noise must be dropped, %d of %d passed", passed, n);
}

int main(void)
{
    test_riddle();
    test_built();
    test_noise();
    if (failures) {
        printf("adsb chip: %d failures\n", failures);
        return 1;
    }
    printf("adsb chip: ok\n");
    return 0;
}
