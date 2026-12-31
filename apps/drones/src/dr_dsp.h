/*
 * Signal processing for the Drone Detector's receiver: complex samples, a
 * transform and nothing else. Buffers belong to the caller.
 */
#pragma once
#include <math.h>
#include <stdint.h>

#define DR_PI 3.14159265358979f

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
static inline float mag2(cf a)
{
    return a.re * a.re + a.im * a.im;
}
/* exp(2 pi i t), t in turns: the whole ones are taken out before going to
 * single precision, which the P4 does in hardware. */
static inline cf turn(double t)
{
    const float f = (float)(t - (double)(int64_t)t) * 2 * DR_PI;
    return (cf){cosf(f), sinf(f)};
}

#define DR_FFT_MAX 4096
/* In place; n a power of two up to DR_FFT_MAX. */
void dr_fft(cf *x, int n);

/* `n` samples taken at 20 MS/s, as at 16: 4n/5 of them, sample m where 5m/4
 * was, their offset removed. Returns how many; the rest of `cap` is zeros. A
 * frame's 9 MHz pass whole; what folds in lands past 6 MHz. */
int dr_from20(const int16_t *in, int n, int16_t *out, int cap);
