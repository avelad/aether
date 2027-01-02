/* The walkie talkie's FM receiver front half, which the LR2021's CPU runs
 * (radio.c), on its own so the host tests build the same code
 * (test/host/test_lora_fm_rx.c).
 *
 *   125 kS/s int16 I/Q (source 2, LoRa SF7 at 31.25 kHz)
 *   -> third-order CIC, 4:1                          31.25 kS/s
 *   -> 15-tap low-pass FIR (7 kHz, Hamming, Q14): the channel filter. With
 *      the CIC: -2 dB at 5 kHz, -8 dB at 7, -23 dB at 9, -37 dB at 10 -- the
 *      P4's 63-tap float filter to within 2 dB
 *   -> power sum |z|^2 (the squelch's in-channel power)
 *   -> discriminator: the angle of z[n] * conj(z[n-1]) by CORDIC, 65536 per
 *      turn per sample, so 2.5 kHz of deviation reads 5243
 *   -> [1 2 1] / 4 and 2:1                           15.625 kS/s int16 out
 *
 * The P4 takes it from there (walkie_rx_process_fm): DC block, de-emphasis,
 * the voice filters, CTCSS and the resampling to 16 kHz.
 *
 * Integer only and no library calls: there is no libgcc in the chip's image. */
#ifndef FM_RX_H
#define FM_RX_H

#include <stdint.h>

#define FM_TAPS   15
#define FM_RING_N 512u                 /* output samples, a power of two */

struct fm_rx {
    uint32_t ci[2][3], cc[2][3];        /* CIC integrators and combs, I and Q: they wrap */
    uint32_t cdec;
    int16_t hi[2 * FM_TAPS], hq[2 * FM_TAPS];   /* FIR history, doubled */
    uint32_t hw;
    int32_t pi, pq;                     /* previous filtered sample */
    int32_t d1, d2;                     /* the last two discriminator values */
    uint32_t half;
    uint32_t pw_lo, pw_hi, pn;          /* power sum (64 bits) and its count */
};

/* Output: int16 discriminator samples. The reader owns `tail`; a sample that
 * finds the ring full is counted in `drops`. */
struct fm_ring {
    volatile int16_t *buf;              /* FM_RING_N entries */
    uint32_t head, tail, drops;
};

static const int16_t FM_H[FM_TAPS] = {
    -25,
    91,
    181,
    -347,
    -986,
    692,
    4914,
    7344,
    4914,
    692,
    -986,
    -347,
    181,
    91,
    -25,
};

/* atan(2^-i) in turns, Q24. Twelve iterations leave at most atan(2^-11): 5 of
 * the 5243 that 2.5 kHz reads, -60 dB. */
#define FM_ITER 12
static const int32_t FM_ATAN[FM_ITER] = {
    2097152,
    1238021,
    654136,
    332050,
    166669,
    83416,
    41718,
    20860,
    10430,
    5215,
    2608,
    1304,
};

/* The angle of (x, y), Q24 turns in (-1/2, 1/2]. |x|, |y| < 2^29. */
static inline int32_t fm_angle(int32_t x, int32_t y)
{
    if (!x && !y) {
        return 0;
    }
    int32_t a = 0;
    if (x < 0) {                        /* into the right half plane */
        a = y >= 0 ? (1 << 23) : -(1 << 23);
        x = -x;
        y = -y;
    }
    /* Scale up so the iterations keep their resolution at any amplitude: the
     * larger of the two under 2^28, at least 2^26, which the gain
     * (1.65 x sqrt 2) keeps under 2^31. */
    uint32_t m = (uint32_t)x | (uint32_t)(y < 0 ? -y : y);
    int lz = __builtin_clz(m);          /* the CPU's norm: m is not 0 here */
    if (lz > 4) {
        x <<= lz - 4;
        y = (int32_t)((uint32_t)y << (lz - 4));
    } else if (lz < 4) {
        x >>= 4 - lz;
        y >>= 4 - lz;
    }
    for (int i = 0; i < FM_ITER; i++) {
        int32_t xs = x >> i;
        int32_t ys = y >> i;
        if (y > 0) {
            x += ys;
            y -= xs;
            a += FM_ATAN[i];
        } else {
            x -= ys;
            y += xs;
            a -= FM_ATAN[i];
        }
    }
    return a;
}

static inline void fm_emit(struct fm_ring *r, int32_t v)
{
    if (r->head - r->tail >= FM_RING_N) {
        r->drops++;
        return;
    }
    if (v > 32767) {
        v = 32767;
    }
    if (v < -32768) {
        v = -32768;
    }
    r->buf[r->head & (FM_RING_N - 1)] = (int16_t)v;
    r->head++;
}

/* One channel-filtered sample at 31.25 kS/s, I and Q. */
static inline void fm_filtered(struct fm_rx *s, struct fm_ring *r, int32_t fi, int32_t fq)
{
    uint32_t p = (uint32_t)(fi * fi) + (uint32_t)(fq * fq);   /* |fi|, |fq| < 2^15 */
    uint32_t lo = s->pw_lo + p;
    s->pw_hi += lo < s->pw_lo;
    s->pw_lo = lo;
    s->pn++;

    /* Halved first so neither product sum can reach 2^31. */
    int32_t x = fi >> 1;
    int32_t y = fq >> 1;
    int32_t re = x * s->pi + y * s->pq;
    int32_t im = y * s->pi - x * s->pq;
    s->pi = x;
    s->pq = y;
    int32_t d = fm_angle(re, im) >> 8;  /* Q16 turns per sample */

    int32_t v = (s->d2 + 2 * s->d1 + d) >> 2;    /* [1 2 1] / 4 */
    s->d2 = s->d1;
    s->d1 = d;
    s->half ^= 1u;
    if (s->half) {
        fm_emit(r, v);
    }
}

/* One decimated CIC output (the integrators' values), I and Q: the combs and
 * the channel filter, at 31.25 kS/s. */
static inline void fm_decimated(struct fm_rx *s, struct fm_ring *r, uint32_t ai2, uint32_t aq2)
{
    int32_t o[2];
    uint32_t in[2] = {ai2, aq2};
    for (int c = 0; c < 2; c++) {
        uint32_t *cc = s->cc[c];
        uint32_t a = in[c];
        uint32_t u = a - cc[0];
        cc[0] = a;
        uint32_t w = u - cc[1];
        cc[1] = u;
        uint32_t z = w - cc[2];
        cc[2] = w;
        int32_t v = (int32_t)z >> 6;    /* the CIC's gain is 4^3, |z| <= 2^21 */
        o[c] = v > 32767 ? 32767 : v;
    }

    uint32_t k = s->hw;
    s->hi[k] = s->hi[k + FM_TAPS] = (int16_t)o[0];
    s->hq[k] = s->hq[k + FM_TAPS] = (int16_t)o[1];
    s->hw = k + 1 == FM_TAPS ? 0 : k + 1;
    const int16_t *xi = s->hi + s->hw;
    const int16_t *xq = s->hq + s->hw;
    int32_t ai = 0;
    int32_t aq = 0;
    for (int t = 0; t < FM_TAPS / 2; t++) {
        int32_t h = FM_H[t];
        ai += h * (xi[t] + xi[FM_TAPS - 1 - t]);
        aq += h * (xq[t] + xq[FM_TAPS - 1 - t]);
    }
    ai += FM_H[FM_TAPS / 2] * xi[FM_TAPS / 2];
    aq += FM_H[FM_TAPS / 2] * xq[FM_TAPS / 2];
    ai >>= 14;
    aq >>= 14;
    /* An overshoot past full scale would overflow the power sum. */
    if (ai > 32767) {
        ai = 32767;
    }
    if (ai < -32767) {
        ai = -32767;
    }
    if (aq > 32767) {
        aq = 32767;
    }
    if (aq < -32767) {
        aq = -32767;
    }
    fm_filtered(s, r, ai, aq);
}

/* `pairs` interleaved int16 I, Q samples at 125 kS/s. The integrators stay in
 * registers for the block: they are the work done at the full rate. */
static inline void fm_block(struct fm_rx *s, struct fm_ring *r, const int16_t *b, uint32_t pairs)
{
    uint32_t i0 = s->ci[0][0];
    uint32_t i1 = s->ci[0][1];
    uint32_t i2 = s->ci[0][2];
    uint32_t q0 = s->ci[1][0];
    uint32_t q1 = s->ci[1][1];
    uint32_t q2 = s->ci[1][2];
    uint32_t cdec = s->cdec;
    const int16_t *end = b + 2 * pairs;
    for (; b < end; b += 2) {
        i0 += (uint32_t)(int32_t)b[0];
        i1 += i0;
        i2 += i1;
        q0 += (uint32_t)(int32_t)b[1];
        q1 += q0;
        q2 += q1;
        if (++cdec < 4) {
            continue;
        }
        cdec = 0;
        fm_decimated(s, r, i2, q2);
    }
    s->ci[0][0] = i0;
    s->ci[0][1] = i1;
    s->ci[0][2] = i2;
    s->ci[1][0] = q0;
    s->ci[1][1] = q1;
    s->ci[1][2] = q2;
    s->cdec = cdec;
}

#endif
