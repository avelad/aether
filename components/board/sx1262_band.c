/* sx1262_band.h has the contract. */
#include "sx1262_band.h"

#include <math.h>
#include <string.h>

/* What some photographs say: the votes for I, those for Q, each 0, 1 or 2 a
 * photograph, and how many had BUSY high. */
#define I0(v)   ((v) & 0x1Fu)
#define Q0(v)   ((v) >> 5 & 0x1Fu)
#define HIGH(v) ((v) >> 10)
#define NEITHER 1u

/* BUSY in the two photographs at the top of a nibble. */
#define PAIR(nibble) (((nibble) >> 1 & 1u) | ((nibble) >> 2 & 2u))

/* `was` is BUSY in the two photographs before, for each is compared with the one
 * two places back (sx1262_band.h). */
static uint16_t votes(unsigned photos, unsigned n, unsigned was)
{
    unsigned v = 0;
    for (unsigned k = 0; k < n; k++) {
        const unsigned high = photos >> (2 * k + 1) & 1u;
        const unsigned vote = (photos >> (2 * k) & 1u) ? 2u : 0u;
        const bool good = high == (was & 1u);
        v += (good && high ? vote : NEITHER) | (good && !high ? vote : NEITHER) << 5 | high << 10;
        was = was >> 1 | high << 1;
    }
    return (uint16_t)v;
}

/* Re and im in one word: adding words adds both. */
static int32_t both(float re, float im)
{
    return (int32_t)((uint32_t)lrintf(re) << 16) + (int32_t)lrintf(im);
}

void sx_band_init(sx_band_t *s)
{
    /* Low-pass at a million a second: Kaiser (beta 3.4), -6 dB at 125 kHz; one
     * half, 16384 in all. */
    static const int16_t half[SX_BAND_TAPS / 2] = {
        -13, -40, -51, -26, 32, 94, 113, 55, -65, -185, -217, -105,
        122, 343, 401, 195, -231, -667, -813, -423, 555, 1904, 3207, 4007
    };
    memset(s, 0, sizeof *s);
    for (unsigned b = 0; b < 1024; b++) {
        s->four[b] = votes(b & 255u, 4, b >> 8);
    }
    for (unsigned b = 0; b < 64; b++) {
        s->two[b] = votes(b & 15u, 2, b >> 4);
    }
    /* The mixer is in the filter: 125 kHz is an eighth of the sign rate, so four
     * signs are half a turn and each group of them starts at 0 or at 180. */
    for (unsigned g = 0; g < SX_BAND_GROUPS; g++) {
        for (unsigned b = 0; b < 16; b++) {
            float re = 0.0f;
            float im = 0.0f;
            for (unsigned k = 0; k < 4; k++) {
                const unsigned tap = 4 * g + k;
                /* 0.8 keeps the worst case inside 16 bits. */
                const float h = 0.8f * (float)half[tap < SX_BAND_TAPS / 2 ? tap : SX_BAND_TAPS - 1 - tap];
                const float a = (b >> k & 1u) ? h : -h;
                const float turn = 0.78539816f * (float)tap;
                re += a * cosf(turn);
                im -= a * sinf(turn);
            }
            s->taps[g][b] = both(re, im);           /* of I */
            s->taps[g][16 + b] = both(-im, re);     /* of Q, a quarter turn on */
        }
    }
}

static int8_t scaled(int32_t sum)
{
    /* A carrier comes to 4/pi * 0.8 * 16384: 90 is what is left of it. */
    sum = (sum * 360) >> 16;
    if (sum > 127) {
        return 127;
    }
    return (int8_t)(sum < -127 ? -127 : sum);
}

static void filter(sx_band_t *s, int8_t *iq)
{
    int32_t sum = 0;
    const uint8_t *h = s->hist + s->at;
    for (unsigned g = 0; g < SX_BAND_GROUPS; g++) {
        sum += s->taps[g][h[g] & 15u] + s->taps[g][16u + (h[g] >> 4)];
    }
    const int32_t im = (int16_t)sum;
    const int32_t re = (sum - im) >> 16;
    s->odd = !s->odd;
    iq[0] = scaled(s->odd ? re : -re);
    iq[1] = scaled(s->odd ? im : -im);
}

bool sx_band_block(sx_band_t *s, const uint8_t *p, size_t bytes, int8_t *iq)
{
    bool good = true;
    unsigned was = s->high;
    unsigned i = s->i;
    unsigned q = s->q;
    for (const uint8_t *end = p + bytes; p < end; iq += 2) {
        unsigned group = 0;
        for (unsigned d = 0; d < 4; d += 2, p += 5) {
            /* Five bytes are two signs of ten photographs. */
            const unsigned b0 = p[0];
            const unsigned b1 = p[1];
            const unsigned b2 = p[2] & 15u;
            const unsigned b3 = p[2] >> 4;
            const unsigned b4 = p[3];
            const unsigned b5 = p[4];
            const unsigned v[2] = {
                (unsigned)s->four[was << 8 | b0] + s->four[PAIR(b0 >> 4) << 8 | b1] + s->two[PAIR(b1 >> 4) << 4 | b2],
                (unsigned)s->two[PAIR(b2) << 4 | b3] + s->four[PAIR(b3) << 8 | b4] + s->four[PAIR(b4 >> 4) << 8 | b5],
            };
            was = PAIR(b5 >> 4);
            for (unsigned k = 0; k < 2; k++) {
                /* A clock is high in about half. */
                good = good && HIGH(v[k]) - 2u <= 6u;
                /* A draw stays as it was. */
                i = I0(v[k]) == 10u ? i : I0(v[k]) > 10u;
                q = Q0(v[k]) == 10u ? q : Q0(v[k]) > 10u;
                group |= (i | q << 4) << (d + k);
            }
        }
        s->hist[s->at] = s->hist[s->at + SX_BAND_GROUPS] = (uint8_t)group;
        s->at = s->at + 1 == SX_BAND_GROUPS ? 0 : s->at + 1;
        filter(s, iq);
    }
    s->high = was;
    s->i = i;
    s->q = q;
    return good;
}
