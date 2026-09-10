/*
 * crypto1 — the MIFARE Classic stream cipher, in software. See crypto1.h for
 * why this exists and where the algorithm comes from.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "crypto1.h"

/* The generator polynomial's taps, split across the odd/even halves the state
 * is stored in. */
#define LF_POLY_ODD   (0x29CE5Cu)
#define LF_POLY_EVEN  (0x870804u)

#define BIT(x, n)     (((x) >> (n)) & 1u)

/* A word crosses the air most-significant byte first but least-significant bit
 * of each byte first; BEBIT walks its 32 bits in that transmitted order. */
#define BEBIT(x, n)   BIT((x), (n) ^ 24)

static inline uint32_t evenparity32(uint32_t x)
{
    return (uint32_t)__builtin_parity(x);
}

/*
 * The 20-bit non-linear filter over the odd taps.
 *
 * The paper builds it from five small boolean sub-functions (two shapes, fa and
 * fb) feeding a fifth (fc). Each constant below is one sub-function's truth
 * table, positioned so its single output bit falls where fc — 0xEC57E80A, itself
 * a 32-entry truth table — reads it. This is the reference (crapto1) packing of
 * that filter, and it is kept exactly: the one thing that would break it is a
 * transposed bit in re-deriving the tables, and that is precisely the error a
 * round-trip test cannot see and a real card would. Its ground truth is a
 * default-key sector read on the board.
 */
static inline uint32_t filter(uint32_t odd)
{
    uint32_t f;
    f  = 0xf22c0u >> (odd       & 0xf) & 16;
    f |= 0x6c9c0u >> (odd >>  4 & 0xf) & 8;
    f |= 0x3c8b0u >> (odd >>  8 & 0xf) & 4;
    f |= 0x1e458u >> (odd >> 12 & 0xf) & 2;
    f |= 0x0d938u >> (odd >> 16 & 0xf) & 1;
    return BIT(0xEC57E80Au, f);
}

void crypto1_init(crypto1_state_t *s, uint64_t key)
{
    s->odd = s->even = 0;
    /* Deal the key's 48 bits alternately into the odd and even taps, most
     * significant first, in the transmitted bit order (the ^7 flips within
     * each byte). */
    for (int i = 47; i > 0; i -= 2) {
        s->odd  = s->odd  << 1 | BIT(key, (uint32_t)((i - 1) ^ 7));
        s->even = s->even << 1 | BIT(key, (uint32_t)(i ^ 7));
    }
}

uint8_t crypto1_bit(crypto1_state_t *s, uint8_t in, int is_encrypted)
{
    uint32_t feedin, t;
    uint8_t  ret = (uint8_t)filter(s->odd);

    /* Feedback: the generator taps, plus the input bit. When `in` is ciphertext
     * (is_encrypted) the keystream bit is folded back in first, which turns it
     * back into the plaintext the LFSR must actually shift in. */
    feedin  = (uint32_t)(ret & (is_encrypted ? 1u : 0u));
    feedin ^= (uint32_t)(in ? 1u : 0u);
    feedin ^= LF_POLY_ODD  & s->odd;
    feedin ^= LF_POLY_EVEN & s->even;
    s->even = s->even << 1 | evenparity32(feedin);

    t = s->odd; s->odd = s->even; s->even = t;

    return ret;
}

uint8_t crypto1_byte(crypto1_state_t *s, uint8_t in, int is_encrypted)
{
    uint8_t ret = 0;
    for (int i = 0; i < 8; i++)
        ret |= (uint8_t)(crypto1_bit(s, (uint8_t)BIT(in, i), is_encrypted) << i);
    return ret;
}

uint32_t crypto1_word(crypto1_state_t *s, uint32_t in, int is_encrypted)
{
    uint32_t ret = 0;
    for (int i = 0; i < 32; i++)
        ret |= (uint32_t)crypto1_bit(s, (uint8_t)BEBIT(in, i), is_encrypted) << (24 ^ i);
    return ret;
}

uint8_t crypto1_peek(const crypto1_state_t *s)
{
    return (uint8_t)filter(s->odd);
}

uint32_t crypto1_prng_successor(uint32_t x, uint32_t n)
{
    /* The 16-bit LFSR behind the tag nonce: x^16 + x^14 + x^13 + x^11 + 1,
     * advanced one shift per step. The byte swaps put the nonce into the order
     * the recurrence wants and then restore it. */
#define SWAPENDIAN(v) ((v) = ((v) >> 8 & 0xff00ffu) | ((v) & 0xff00ffu) << 8, (v) = (v) >> 16 | (v) << 16)
    SWAPENDIAN(x);
    while (n--)
        x = x >> 1 | (x >> 16 ^ x >> 18 ^ x >> 19 ^ x >> 21) << 31;
    SWAPENDIAN(x);
    return x;
#undef SWAPENDIAN
}

uint8_t crypto1_oddparity(uint8_t x)
{
    /* 1 when x has an even number of set bits, so that the byte plus this bit
     * carries an odd number in all — ISO 14443-A's odd parity. */
    return (uint8_t)(!__builtin_parity(x));
}
