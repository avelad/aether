/* zoom_fft.h has the contract. */
#include "zoom_fft.h"

#include <math.h>

#define PI2 6.2831853f

void zoom_fft_init(zoom_fft_t *z)
{
    for (unsigned w = 0; w < 2; w++) {
        const unsigned n = ZOOM_FFT_BINS << w;
        for (unsigned k = 0; k < n; k++) {
            /* Sums to 1, so a carrier reads its own length. */
            z->window[w][k] = (1.0f - cosf(PI2 * (float)k / (float)n)) / (float)n;
        }
    }
    for (unsigned k = 0; k < ZOOM_FFT_MAX / 2; k++) {
        z->cosine[k] = cosf(PI2 * (float)k / ZOOM_FFT_MAX);
        z->sine[k] = -sinf(PI2 * (float)k / ZOOM_FFT_MAX);
    }
}

/* Radix 2, in place, the input already in bit-reversed order. */
static void transform(zoom_fft_t *z, unsigned n)
{
    for (unsigned len = 1; len < n; len *= 2) {
        const unsigned turn = ZOOM_FFT_MAX / (2 * len);
        for (unsigned k = 0; k < len; k++) {
            const float c = z->cosine[k * turn];
            const float s = z->sine[k * turn];
            for (unsigned a = k; a < n; a += 2 * len) {
                const unsigned b = a + len;
                const float re = z->re[b] * c - z->im[b] * s;
                const float im = z->re[b] * s + z->im[b] * c;
                z->re[b] = z->re[a] - re;
                z->im[b] = z->im[a] - im;
                z->re[a] += re;
                z->im[a] += im;
            }
        }
    }
}

void zoom_fft_run(zoom_fft_t *z, const int8_t *iq, bool half, uint8_t bins[ZOOM_FFT_BINS])
{
    const unsigned n = half ? 2 * ZOOM_FFT_BINS : ZOOM_FFT_BINS;
    const float *w = z->window[half];
    for (unsigned k = 0, at = 0; k < n; k++) {
        z->re[at] = w[k] * (float)iq[2 * k];
        z->im[at] = w[k] * (float)iq[2 * k + 1];
        unsigned bit = n / 2;
        for (; bit && (at & bit); bit /= 2) {
            at ^= bit;
        }
        at |= bit;
    }
    transform(z, n);
    for (unsigned k = 0; k < ZOOM_FFT_BINS; k++) {
        const unsigned at = (k + n - ZOOM_FFT_BINS / 2) % n;
        const float p = z->re[at] * z->re[at] + z->im[at] * z->im[at];
        const float v = (float)ZOOM_FFT_UNIT + 20.0f * log10f(p + 1e-9f) + 0.5f;
        if (v > 255.0f) {
            bins[k] = 255;
        } else {
            bins[k] = (uint8_t)(v < 0.0f ? 0.0f : v);
        }
    }
}
