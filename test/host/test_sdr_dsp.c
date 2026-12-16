/* components/sdr_dsp against answers worked out from the signals fed in:
 * a direct DFT for the transform, Parseval for the power scale (a full-scale
 * carrier is 0 dBFS, white noise of known variance its mean square), and the
 * bin a carrier must land on from its frequency. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sdr_dsp.h"

static int fails;

#define CHECK(c, m)                    \
    do {                               \
        if (!(c)) {                    \
            printf("  FAIL: %s\n", m); \
            fails++;                   \
        }                              \
    } while (0)

static void near(double got, double want, double tol, const char *msg)
{
    if (fabs(got - want) > tol) {
        printf("  FAIL: %s -> %.4f, want %.4f +/- %.4f\n", msg, got, want, tol);
        fails++;
    }
}

static uint32_t s_rng = 12345;
static double uniform(void)
{
    s_rng = s_rng * 1664525u + 1013904223u;
    return ((s_rng >> 8) + 0.5) / 16777216.0;
}
static double gauss(void)
{
    return sqrt(-2.0 * log(uniform())) * cos(2.0 * M_PI * uniform());
}

static void test_fft(void)
{
    printf("fft:\n");
    enum { N = 64 };
    float re[N], im[N];
    double xr[N], xi[N];
    for (int i = 0; i < N; i++) {
        xr[i] = re[i] = (float)(uniform() - 0.5);
        xi[i] = im[i] = (float)(uniform() - 0.5);
    }
    sdr_dsp_fft(re, im, N);
    double worst = 0;
    for (int k = 0; k < N; k++) {
        double sr = 0, si = 0;
        for (int i = 0; i < N; i++) {
            const double a = -2.0 * M_PI * k * i / N;
            sr += xr[i] * cos(a) - xi[i] * sin(a);
            si += xr[i] * sin(a) + xi[i] * cos(a);
        }
        const double e = hypot(re[k] - sr, im[k] - si);
        worst = e > worst ? e : worst;
    }
    near(worst, 0, 1e-4, "matches a direct DFT on random input");
}

/* A carrier `bin` bins above the centre, amplitude `amp`, as the C6 delivers
 * it when `mirrored` (Q negated), plus an offset on I. */
static void carrier(int16_t *iq, size_t n, double bin, double amp, bool mirrored, int offset)
{
    for (size_t s = 0; s < n; s++) {
        const double a = 2.0 * M_PI * bin * (double)s / SDR_DSP_NFFT;
        iq[2 * s] = (int16_t)lround(amp * cos(a)) + offset;
        iq[2 * s + 1] = (int16_t)lround((mirrored ? -1 : 1) * amp * sin(a));
    }
}

static int strongest(const float *p)
{
    int k = 0;
    for (int i = 1; i < (int)SDR_DSP_NFFT; i++) {
        k = p[i] > p[k] ? i : k;
    }
    return k;
}

static void test_psd(void)
{
    printf("psd:\n");
    static int16_t iq[2 * 4092];
    static float p[SDR_DSP_NFFT];

    carrier(iq, 4092, 100, 511, false, 0);
    CHECK(sdr_dsp_psd(iq, 4092, false, p), "a full burst transforms");
    double sum = 0;
    for (unsigned k = 0; k < SDR_DSP_NFFT; k++) {
        sum += p[k];
    }
    near(10 * log10(sum), 0.0, 0.05, "a full-scale carrier sums to 0 dBFS");
    CHECK(strongest(p) == (int)SDR_DSP_NFFT / 2 + 100, "and lands 100 bins above the centre");

    /* The C6's own orientation: the same carrier, Q negated. */
    carrier(iq, 4092, 100, 511, true, 0);
    sdr_dsp_psd(iq, 4092, true, p);
    CHECK(strongest(p) == (int)SDR_DSP_NFFT / 2 + 100, "a mirrored burst is put the right way up");
    sdr_dsp_psd(iq, 4092, false, p);
    CHECK(strongest(p) == (int)SDR_DSP_NFFT / 2 - 100, "and read as delivered it lands below the centre");

    /* An offset of 100 counts is -14 dBFS at the centre; the mean comes off. */
    carrier(iq, 4092, 300, 100, false, 100);
    sdr_dsp_psd(iq, 4092, false, p);
    near(10 * log10(p[SDR_DSP_NFFT / 2] + 1e-20), -100, 40, "the converter's offset is removed");
    CHECK(p[SDR_DSP_NFFT / 2] < p[SDR_DSP_NFFT / 2 + 300] * 1e-6, "the centre bin is 60 dB under the carrier");

    /* White noise, sigma 40 a side: mean square 2 * 40^2 / 511^2. */
    for (size_t s = 0; s < 4092; s++) {
        iq[2 * s] = (int16_t)lround(40 * gauss());
        iq[2 * s + 1] = (int16_t)lround(40 * gauss());
    }
    sdr_dsp_psd(iq, 4092, true, p);
    sum = 0;
    for (unsigned k = 0; k < SDR_DSP_NFFT; k++) {
        sum += p[k];
    }
    near(10 * log10(sum), 10 * log10(2.0 * 40 * 40 / (511.0 * 511.0)), 0.3, "noise sums to its mean square");
    CHECK(!sdr_dsp_psd(iq, 2047, true, p), "fewer samples than one transform is refused");
}

static void test_steps(void)
{
    printf("steps:\n");
    static int16_t iq[2 * 4092];
    static float p[SDR_DSP_NFFT];
    /* 80 MS/s: a bin is 39.0625 kHz, so +5 MHz is bin 128. */
    carrier(iq, 4092, 128, 511, true, 0);
    sdr_dsp_psd(iq, 4092, true, p);

    uint32_t f[41];
    float db[41];
    bool filled[41];
    for (int i = 0; i < 41; i++) {
        f[i] = 2422000000u + (uint32_t)i * 1000000u; /* 2422..2462 MHz */
        db[i] = -999;
        filled[i] = false;
    }
    sdr_dsp_steps(p, 80e6, 2442e6, 18e6, 150e3, f, 41, db, filled);
    CHECK(!filled[0] && !filled[1] && db[1] == -999, "steps more than 18 MHz below the centre are left alone");
    CHECK(filled[2] && filled[37], "2424 to 2459 MHz are filled");
    CHECK(!filled[38], "2460 MHz is past the usable stretch");
    near(db[25], 0.0, 0.1, "the 1 MHz step holding the carrier reads 0 dBFS");
    CHECK(db[24] < -60 && db[26] < -60, "its neighbours read the window's skirt, 60 dB down");
    CHECK(filled[20] && db[20] < -60, "the centre step is filled from outside the notch");

    /* Steps narrower than a bin take the nearest one. */
    uint32_t fine[3] = {2446990000u, 2447000000u, 2447010000u};
    float dbf[3];
    bool ff[3] = {false, false, false};
    sdr_dsp_steps(p, 80e6, 2442e6, 18e6, 150e3, fine, 3, dbf, ff);
    CHECK(ff[1] && dbf[1] > -7, "a 10 kHz step on the carrier reads its bin");
}

int main(void)
{
    test_fft();
    test_psd();
    test_steps();
    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("sdr_dsp: all pass\n");
    return 0;
}
