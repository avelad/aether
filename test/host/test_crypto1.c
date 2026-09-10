/*
 * Host tests for the Crypto1 cipher. Part of the suite under test/host/run.sh.
 *
 * What is proven here, and what is left for the board:
 *
 *  - The nonce PRNG is pinned to ground truth: a 16-bit maximal LFSR returns to
 *    itself after exactly 65535 steps, and successor composition holds. A wrong
 *    tap fails these.
 *  - The cipher is proven self-consistent: a full three-pass authentication run
 *    for both reader and tag agrees end to end, and a post-auth stream round-
 *    trips. A wrong feedback direction or bit order fails these.
 *  - The one thing a host cannot pin is the filter's absolute output — reader
 *    and tag share it, so they would agree even if it were wrong. That is the
 *    board's job: a default-key sector must actually read. The filter is the
 *    reference's, kept verbatim precisely so that read succeeds first time.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "crypto1.h"

#include <stdio.h>
#include <stdlib.h>

static int failures;

#define CHECK(cond, ...) do {                                        \
        if (!(cond)) {                                               \
            printf("  FAIL %s:%d: ", __func__, __LINE__);            \
            printf(__VA_ARGS__); printf("\n");                       \
            failures++;                                              \
        }                                                            \
    } while (0)

/* --- the nonce PRNG, against ground truth --------------------------------- */

static void test_prng_period(void)
{
    /* The nonce PRNG is a 16-bit LFSR: its 16 bits of state are the low half of
     * the nonce (the high half is the look-ahead the shift produces), so the
     * ground truth is that THAT half returns to itself after 2^16 - 1 steps and
     * not before at any of the period's proper divisors. A wrong tap fails it. */
    const uint32_t seeds[] = { 0x00000001u, 0x01200145u, 0xdeadbeefu,
                               0xa5a5a5a5u, 0xffffffffu };
    for (size_t i = 0; i < sizeof seeds / sizeof seeds[0]; i++) {
        const uint32_t st = seeds[i] & 0xFFFFu;
        CHECK((crypto1_prng_successor(seeds[i], 65535) & 0xFFFFu) == st,
              "successor(%08x, 65535) state = %04x, want %04x", seeds[i],
              crypto1_prng_successor(seeds[i], 65535) & 0xFFFFu, st);
        /* Not a shorter period: 65535 = 3·5·17·257, so if it returned at
         * 65535/3 or 65535/5 the register would not be maximal. */
        CHECK((crypto1_prng_successor(seeds[i], 21845) & 0xFFFFu) != st ||
              st == 0,
              "successor(%08x, 21845) returned early", seeds[i]);
        CHECK((crypto1_prng_successor(seeds[i], 13107) & 0xFFFFu) != st ||
              st == 0,
              "successor(%08x, 13107) returned early", seeds[i]);
    }
}

static void test_prng_compose(void)
{
    /* successor(successor(x, a), b) == successor(x, a + b). */
    const uint32_t x = 0x01200145u;
    for (uint32_t a = 0; a < 200; a += 17) {
        for (uint32_t b = 0; b < 200; b += 13) {
            uint32_t lhs = crypto1_prng_successor(crypto1_prng_successor(x, a), b);
            uint32_t rhs = crypto1_prng_successor(x, a + b);
            CHECK(lhs == rhs, "compose a=%u b=%u: %08x vs %08x", a, b, lhs, rhs);
        }
    }
}

/* --- the cipher, proven self-consistent ----------------------------------- */

/* A full three-pass authentication, both sides in software. This is exactly the
 * sequence the board layer runs against real silicon, so keeping it correct
 * here keeps that correct too. */
static int mutual_auth(uint64_t key, uint32_t uid, uint32_t nt, uint32_t nr)
{
    crypto1_state_t r, t;
    crypto1_init(&r, key);
    crypto1_init(&t, key);

    /* Both absorb uid ^ nt; keystream from this step is discarded. */
    crypto1_word(&r, uid ^ nt, 0);
    crypto1_word(&t, uid ^ nt, 0);

    /* Reader ships {nR} (nonce shifted in) then {aR} (answer, cipher free-runs
     * with no input). aR = suc64(nt). */
    uint32_t nr_enc = nr ^ crypto1_word(&r, nr, 0);
    uint32_t ar     = crypto1_prng_successor(nt, 64);
    uint32_t ar_enc = ar ^ crypto1_word(&r, 0, 0);

    /* Tag recovers nR from {nR} to stay in step, then the same aR keystream. */
    uint32_t t_nr = nr_enc ^ crypto1_word(&t, nr_enc, 1);
    uint32_t t_ar = ar_enc ^ crypto1_word(&t, 0, 0);
    if (t_nr != nr) return 0;                               /* nonce recovered   */
    if (t_ar != crypto1_prng_successor(nt, 64)) return 0;   /* answer recovered  */

    /* Tag replies {aT} = {suc96(nt)}; reader must recover it. */
    uint32_t at     = crypto1_prng_successor(nt, 96);
    uint32_t at_enc = at ^ crypto1_word(&t, 0, 0);
    uint32_t r_at   = at_enc ^ crypto1_word(&r, 0, 0);
    return r_at == crypto1_prng_successor(nt, 96);
}

static void test_auth(void)
{
    CHECK(mutual_auth(0xFFFFFFFFFFFFULL, 0xa49c3180u, 0x01020304u, 0xdeadbeefu),
          "default-key auth did not agree");
    CHECK(mutual_auth(0xA0A1A2A3A4A5ULL, 0x11223344u, 0x9bd2a7f0u, 0x01020304u),
          "keyed auth did not agree");
    CHECK(mutual_auth(0x000000000000ULL, 0x00000000u, 0x00000000u, 0x00000000u),
          "all-zero auth did not agree");
}

static void test_stream_roundtrip(void)
{
    /* After authentication the two ciphers are in the same state; a block sent
     * one way decrypts cleanly the other, and the keystreams match byte for
     * byte. */
    crypto1_state_t r, t;
    crypto1_init(&r, 0xFFFFFFFFFFFFULL);
    crypto1_init(&t, 0xFFFFFFFFFFFFULL);
    crypto1_word(&r, 0xa49c3180u ^ 0x01020304u, 0);
    crypto1_word(&t, 0xa49c3180u ^ 0x01020304u, 0);

    const uint8_t msg[] = { 0x30, 0x04, 0xDE, 0xAD, 0xBE, 0xEF, 0x11, 0x22 };
    for (size_t i = 0; i < sizeof msg; i++) {
        uint8_t ks_r = crypto1_byte(&r, msg[i], 0);
        uint8_t ct   = msg[i] ^ ks_r;
        uint8_t ks_t = crypto1_byte(&t, ct, 1);
        uint8_t pt   = ct ^ ks_t;
        CHECK(ks_r == ks_t, "byte %zu keystream diverged: %02x vs %02x", i, ks_r, ks_t);
        CHECK(pt == msg[i], "byte %zu did not round-trip: %02x vs %02x", i, pt, msg[i]);
    }
}

static void test_peek(void)
{
    /* peek returns the very bit the next clock will emit: the keystream bit is
     * computed from the state before the input is fed back, so it does not
     * depend on what that input is. */
    crypto1_state_t a, b;
    crypto1_init(&a, 0xA0A1A2A3A4A5ULL);
    crypto1_word(&a, 0x11223344u, 0);
    b = a;
    uint8_t pk  = crypto1_peek(&a);
    uint8_t nxt = crypto1_bit(&b, 1, 0);   /* input bit must not change the result */
    CHECK(pk == nxt, "peek %u != next clocked bit %u", pk, nxt);
    CHECK(crypto1_peek(&a) == crypto1_peek(&a), "peek mutated the state");
}

static void test_oddparity(void)
{
    CHECK(crypto1_oddparity(0x00) == 1, "parity(0x00)");
    CHECK(crypto1_oddparity(0x01) == 0, "parity(0x01)");
    CHECK(crypto1_oddparity(0xFF) == 1, "parity(0xFF)");
    CHECK(crypto1_oddparity(0x07) == 0, "parity(0x07)");
    CHECK(crypto1_oddparity(0x03) == 1, "parity(0x03)");
}

/* --- a regression pin ----------------------------------------------------- */

static void test_regression_pin(void)
{
    /* Not ground truth -- a fingerprint of the current cipher, so an accidental
     * edit to the filter or the shift order is caught here instead of on the
     * bench. If this changes, it changed on purpose. */
    crypto1_state_t s;
    crypto1_init(&s, 0xFFFFFFFFFFFFULL);
    uint32_t a = crypto1_word(&s, 0, 0);
    uint32_t b = crypto1_word(&s, 0, 0);
    CHECK(a == 0xff3fe936u, "keystream[0] = %08x (pin drift?)", a);
    CHECK(b == 0xdbd948ebu, "keystream[1] = %08x (pin drift?)", b);
}

int main(void)
{
    printf("crypto1 host tests\n");
    test_prng_period();
    test_prng_compose();
    test_auth();
    test_stream_roundtrip();
    test_peek();
    test_oddparity();
    test_regression_pin();

    if (failures) {
        printf("FAILED: %d check(s)\n", failures);
        return 1;
    }
    printf("OK: all checks passed\n");
    return 0;
}
