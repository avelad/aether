/*
 * Signal processing the 4G and 5G decoders share. Complex samples come as
 * the co-processor hands them over (os_rf.h): int16 I and Q, a DC offset in
 * them. Working buffers are static, a megabyte in all: one decoder task.
 */
#pragma once
#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#define CL_2PI 6.283185307179586
#define CL_TS  (1.0 / 30.72e6) /* the specifications' time unit, seconds */

typedef struct {
    float re, im;
} cf;

static inline cf mul(cf a, cf b)
{
    return (cf){a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re};
}
/* a times the conjugate of b */
static inline cf mulc(cf a, cf b)
{
    return (cf){a.re * b.re + a.im * b.im, a.im * b.re - a.re * b.im};
}
/* exp(i p). The P4 has no double unit: the angle is reduced once, then single. */
static inline cf rot(double p)
{
    p *= 1 / CL_2PI;
    const float f = (float)(p - (int)p) * (float)CL_2PI;
    return (cf){cosf(f), sinf(f)};
}
static inline float mag2(cf a)
{
    return a.re * a.re + a.im * a.im;
}
static inline float clipf(float v, float limit)
{
    if (v > limit) {
        return limit;
    }
    return v < -limit ? -limit : v;
}

/* In place, n of 1024, 2048, 4096 or 16384. */
void cl_fft(cf *x, int n);
/* The same for x already in the transform's own order: x[i] holds sample
 * cl_fft_order(n)[i]. Reordering takes a sixth of the time. */
const uint16_t *cl_fft_order(int n);
void cl_fft_ordered(cf *x, int n);

/* OFDM symbols at 16 or 40 MS/s, where one is not a power of two long:
 * Bluestein's transform gives the m 15 kHz subcarriers from k0 on. */
void cl_ofdm_init(int msps, int k0, int m);
/* The symbol whose useful part starts `start` samples into the burst. The
 * window opens `early` samples before, inside the cyclic prefix; `cfo` Hz is
 * taken out. False when the burst does not hold the whole of it. */
bool cl_ofdm_symbol(
    const int16_t *iq, int n, float mr, float mi, double start, double early, double cfo, cf *out);
void cl_mean(const int16_t *iq, int n, float *r, float *i);

typedef struct {
    uint32_t a, b;
} gold_t;
gold_t cl_gold(uint32_t c_init);
static inline int gold_bit(gold_t *g)
{
    const int o = (g->a ^ g->b) & 1;
    const uint32_t x = ((g->a >> 3) ^ g->a) & 1;
    const uint32_t y = ((g->b >> 3) ^ (g->b >> 2) ^ (g->b >> 1) ^ g->b) & 1;
    g->a = (g->a >> 1) | (x << 30);
    g->b = (g->b >> 1) | (y << 30);
    return o;
}
/* The next QPSK symbol of a pilot sequence. */
static inline cf qp(gold_t *g)
{
    const float a = gold_bit(g) ? -(float)M_SQRT1_2 : (float)M_SQRT1_2;
    const float b = gold_bit(g) ? -(float)M_SQRT1_2 : (float)M_SQRT1_2;
    return (cf){a, b};
}
void cl_descramble(float *e, int n, uint32_t c_init);
/* CRC of n bits (one a byte), `w` wide, continuing from r. */
uint32_t cl_crc(const uint8_t *b, int n, uint32_t poly, int w, uint32_t r);
uint32_t cl_bits(const uint8_t *b, int n);

/* The channel at subcarriers a..b-1 from n pilots h at subcarriers k: the
 * common delay out, then a moving mean over +-span. Turns h in place;
 * returns the noise power. */
float cl_channel(cf *h, const int16_t *k, int n, int span, int a, int b, cf *H);

/* One subframe or slot: 14 symbols of CL_ROW subcarriers. */
#define CL_ROW 1201
extern cf cl_grid[14 * CL_ROW];
/* Seconds from a subframe's start to symbol l's useful part. */
double cl_symbol_at(int l);
