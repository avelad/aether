/* zoom_fft against tones whose bin and level follow from arithmetic, and
 * against a discrete Fourier sum worked out term by term. */
#include "zoom_fft.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define PI2 6.283185307179586

static int fails;
#define CHECK(c, ...)                                   \
    do {                                                \
        if (!(c)) {                                     \
            printf("FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                        \
            printf("\n");                               \
            fails++;                                    \
        }                                               \
    } while (0)

static zoom_fft_t z;
static int8_t iq[2 * ZOOM_FFT_MAX];
static uint8_t bins[ZOOM_FFT_BINS];

static void tone(double turns, double a)
{
    for (int k = 0; k < ZOOM_FFT_MAX; k++) {
        iq[2 * k] = (int8_t)lrint(a * cos(PI2 * turns * k));
        iq[2 * k + 1] = (int8_t)lrint(a * sin(PI2 * turns * k));
    }
}

int main(void)
{
    zoom_fft_init(&z);
    for (int half = 0; half < 2; half++) {
        const int n = half ? 512 : 256;
        for (int b = -120; b <= 120; b += 40) {
            tone((double)b / n, 100);
            zoom_fft_run(&z, iq, half, bins);
            /* 100 long is 40 dB, 80 halves. */
            CHECK(abs(bins[128 + b] - (ZOOM_FFT_UNIT + 80)) <= 1, "half %d bin %d reads %u", half, b, bins[128 + b]);
            for (int k = 0; k < ZOOM_FFT_BINS; k++) {
                CHECK(abs(k - 128 - b) < 3 || bins[k] < ZOOM_FFT_UNIT + 5, "half %d, %d shows at %d: %u", half, b,
                    k - 128, bins[k]);
            }
        }
        /* Anything: the sum itself. */
        srand(7);
        for (int k = 0; k < 2 * n; k++) {
            iq[k] = (int8_t)(rand() % 201 - 100);
        }
        zoom_fft_run(&z, iq, half, bins);
        for (int k = 0; k < ZOOM_FFT_BINS; k++) {
            double re = 0;
            double im = 0;
            for (int t = 0; t < n; t++) {
                const double w = (1 - cos(PI2 * t / n)) / n;
                const double p = -PI2 * (k - 128) * t / n;
                re += w * (iq[2 * t] * cos(p) - iq[2 * t + 1] * sin(p));
                im += w * (iq[2 * t] * sin(p) + iq[2 * t + 1] * cos(p));
            }
            const double want = ZOOM_FFT_UNIT + 20 * log10(re * re + im * im);
            CHECK(fabs(bins[k] - want) <= 1.0, "half %d bin %d: %u, the sum gives %.1f", half, k, bins[k], want);
        }
    }
    printf("zoom fft: %s\n", fails ? "FAILED" : "ok");
    return fails != 0;
}
