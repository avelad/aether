#include "sdr_dsp.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#else
#define EXT_RAM_BSS_ATTR
#endif

#define FULL_SCALE 511.0f
#define FFT_MAX    4096u

/* One table for every size: the twiddle for size n at index k is the one for
 * FFT_MAX at k * FFT_MAX / n. Filled on first use, from the one task that
 * computes spectra. */
/* 40 KB of tables and work space all told: PSRAM, never internal .bss. */
EXT_RAM_BSS_ATTR static float s_cos[FFT_MAX / 2];
EXT_RAM_BSS_ATTR static float s_sin[FFT_MAX / 2];
static bool s_table;

static void table(void)
{
    if (s_table) {
        return;
    }
    for (unsigned k = 0; k < FFT_MAX / 2; k++) {
        const double a = -2.0 * M_PI * (double)k / (double)FFT_MAX;
        s_cos[k] = (float)cos(a);
        s_sin[k] = (float)sin(a);
    }
    s_table = true;
}

void sdr_dsp_fft(float *re, float *im, unsigned n)
{
    if (n < 2 || n > FFT_MAX || (n & (n - 1)) != 0) {
        return;
    }
    table();
    /* Bit-reversed order first, then log2(n) passes of butterflies. */
    for (unsigned i = 1, j = 0; i < n; i++) {
        unsigned bit = n >> 1;
        for (; j & bit; bit >>= 1) {
            j ^= bit;
        }
        j ^= bit;
        if (i < j) {
            float t = re[i];
            re[i] = re[j];
            re[j] = t;
            t = im[i];
            im[i] = im[j];
            im[j] = t;
        }
    }
    for (unsigned len = 2; len <= n; len <<= 1) {
        const unsigned half = len >> 1;
        const unsigned stride = FFT_MAX / len;
        for (unsigned i = 0; i < n; i += len) {
            for (unsigned k = 0; k < half; k++) {
                const float wr = s_cos[k * stride];
                const float wi = s_sin[k * stride];
                const unsigned a = i + k;
                const unsigned b = a + half;
                const float tr = re[b] * wr - im[b] * wi;
                const float ti = re[b] * wi + im[b] * wr;
                re[b] = re[a] - tr;
                im[b] = im[a] - ti;
                re[a] += tr;
                im[a] += ti;
            }
        }
    }
}

bool sdr_dsp_psd(const int16_t *iq, size_t samples, bool mirrored, float *psd)
{
    const unsigned n = SDR_DSP_NFFT;
    if (iq == NULL || psd == NULL || samples < n) {
        return false;
    }
    EXT_RAM_BSS_ATTR static float win[SDR_DSP_NFFT];
    EXT_RAM_BSS_ATTR static float re[SDR_DSP_NFFT];
    EXT_RAM_BSS_ATTR static float im[SDR_DSP_NFFT];
    static bool have_win;
    static float win_pow;
    if (!have_win) {
        win_pow = 0;
        for (unsigned i = 0; i < n; i++) {
            win[i] = (float)(0.5 - 0.5 * cos(2.0 * M_PI * (double)i / (double)n));
            win_pow += win[i] * win[i];
        }
        have_win = true;
    }

    /* The converter's offset, measured over the whole burst. */
    double mi = 0;
    double mq = 0;
    for (size_t s = 0; s < samples; s++) {
        mi += iq[2 * s];
        mq += iq[2 * s + 1];
    }
    const float oi = (float)(mi / (double)samples);
    const float oq = (float)(mq / (double)samples);
    const float sign = mirrored ? -1.0f : 1.0f;

    memset(psd, 0, sizeof(float) * n);
    /* Half-overlapping transforms, the last one ending on the last sample so
     * none of the burst goes unused. */
    unsigned segs = 0;
    for (size_t start = 0;; start += n / 2) {
        if (start + n > samples) {
            start = samples - n;
        }
        for (unsigned i = 0; i < n; i++) {
            re[i] = ((float)iq[2 * (start + i)] - oi) / FULL_SCALE * win[i];
            im[i] = sign * ((float)iq[2 * (start + i) + 1] - oq) / FULL_SCALE * win[i];
        }
        sdr_dsp_fft(re, im, n);
        for (unsigned k = 0; k < n; k++) {
            psd[(k + n / 2) % n] += re[k] * re[k] + im[k] * im[k];
        }
        segs++;
        if (start + n >= samples) {
            break;
        }
    }
    /* Parseval: dividing by n and by the window's own power makes the bins sum
     * to the signal's mean square. */
    const float scale = 1.0f / ((float)n * win_pow * (float)segs);
    for (unsigned k = 0; k < n; k++) {
        psd[k] *= scale;
    }
    return true;
}

static int clamp_bin(int k)
{
    if (k < 0) {
        return 0;
    }
    return k >= (int)SDR_DSP_NFFT ? (int)SDR_DSP_NFFT - 1 : k;
}

/* The power of one step: the bins whose centre falls in [lo, hi), the notch
 * left out and the rest scaled up for it. Narrower than a bin, or all of it
 * in the notch: the nearest bin outside the notch, on the step's own side of
 * the centre. */
static double step_power(const float *psd, double bin_hz, double rel_lo, double rel_hi, double rel_f, double notch_hz)
{
    const int mid = (int)SDR_DSP_NFFT / 2;
    int k0 = (int)ceil(rel_lo / bin_hz) + mid;
    int k1 = (int)ceil(rel_hi / bin_hz) + mid;
    k0 = k0 < 0 ? 0 : k0;
    k1 = k1 > (int)SDR_DSP_NFFT ? (int)SDR_DSP_NFFT : k1;
    double sum = 0;
    int used = 0;
    for (int k = k0; k < k1; k++) {
        if (fabs((k - mid) * bin_hz) >= notch_hz) {
            sum += psd[k];
            used++;
        }
    }
    if (used > 0) {
        return sum * (double)(k1 - k0) / used;
    }
    int k = (int)lround(rel_f / bin_hz) + mid;
    const int notch_bins = (int)ceil((notch_hz / bin_hz) - 1e-9);
    if (abs(k - mid) < notch_bins) {
        k = rel_f >= 0 ? mid + notch_bins : mid - notch_bins;
    }
    return psd[clamp_bin(k)];
}

void sdr_dsp_steps(const float *psd, double rate_hz, double centre_hz, double usable_hz, double notch_hz,
    const uint32_t *freq_hz, uint16_t n, float *db, bool *filled)
{
    if (psd == NULL || freq_hz == NULL || db == NULL || filled == NULL || n == 0 || rate_hz <= 0) {
        return;
    }
    const double bin_hz = rate_hz / (double)SDR_DSP_NFFT;
    for (uint16_t i = 0; i < n; i++) {
        const double f = freq_hz[i];
        if (f < centre_hz - usable_hz || f >= centre_hz + usable_hz) {
            continue;
        }
        /* Each step stands for the stretch halfway to its neighbours. */
        double below = bin_hz / 2;
        if (i > 0) {
            below = (f - freq_hz[i - 1]) / 2;
        } else if (n > 1) {
            below = (freq_hz[1] - f) / 2;
        }
        const double above = i + 1 < n ? (freq_hz[i + 1] - f) / 2 : below;
        const double sum =
            step_power(psd, bin_hz, f - below - centre_hz, f + above - centre_hz, f - centre_hz, notch_hz);
        db[i] = (float)(10.0 * log10(sum > 1e-13 ? sum : 1e-13));
        filled[i] = true;
    }
}
