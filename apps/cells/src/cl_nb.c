/* NB-IoT's broadcast channels (cl_nb.h). */
#include "cl_nb.h"

#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "cl_code.h"

#define FFT    1024
#define CORR   196 /* samples of the primary signal: symbols 3 to 13 */
#define STEP   (FFT - CORR + 1)
#define BIN    ((float)CL_N_RATE / FFT)
#define HOP    2 /* transform bins from a frequency tried to the next: 488 Hz */
#define FRAMES 12 /* of a search at most */
#define BLOCKS (FRAMES * CL_N_FRAME / STEP + 1)
#define PEAKS  16
#define ALIKE  700 /* Hz: a carrier's cells are as close as that */
#define NOISE  4.5f /* a primary signal's score: over it, its secondary is looked for */
#define SURE   4.0f /* and the secondary's: noise alone gives 1 */

/* In 1/1.92 MHz, the unit the symbols are whole in: where each one's useful
 * part starts in the subframe. */
static int useful(int l)
{
    return l * 137 + 10 + (l >= 7 ? 1 : 0);
}
static cf csum(cf a, cf b)
{
    return (cf){a.re + b.re, a.im + b.im};
}

/* ---- the primary signal: subframe 5 of every frame (10.2.7.1) ---- */

static cf s_ref[CORR];      /* as it is sent, energy 1 */
static cf s_ref_f[FFT];     /* its transform */
static bool s_ref_done;
static void ref_make(void)
{
    static const int8_t COVER[11] = {1, 1, 1, 1, -1, -1, 1, 1, 1, -1, 1};
    if (s_ref_done) {
        return;
    }
    const double first = useful(3) - 9;
    float e = 0;
    memset(s_ref_f, 0, sizeof s_ref_f);
    for (int i = 0; i < CORR; i++) {
        const double t = first + i * 1.92e6 / CL_N_RATE;
        int l = 3;
        while (l < 13 && t >= useful(l + 1) - (l + 1 == 7 ? 10 : 9) - 1e-9) {
            l++;
        }
        cf v = {0, 0};
        for (int k = 0; k < 11; k++) {
            const double carrier = CL_2PI * fmod((k - 5.5) * (t - useful(l)) / 128, 1);
            const cf a = rot(carrier - CL_2PI * (5 * k * (k + 1) % 22) / 22.0);
            v = csum(v, a);
        }
        s_ref[i] = (cf){v.re * COVER[l - 3], v.im * COVER[l - 3]};
        e += mag2(v);
    }
    const float g = 1 / sqrtf(e);
    for (int i = 0; i < CORR; i++) {
        s_ref[i].re *= g;
        s_ref[i].im *= g;
        s_ref_f[i] = s_ref[i];
    }
    cl_fft(s_ref_f, FFT);
    s_ref_done = true;
}

/* ---- the secondary: subframe 9 of even frames (10.2.7.2) ---- */

/* How well subframe 9's 132 elements fit each cell and each quarter turn;
 * added to sum[504][4], the turn moved on by `turn`. */
static void nsss_add(const cf grid[14][12], int turn, float sum[504][4])
{
    static cf zc[131];
    static bool done;
    static const uint8_t WALSH[4] = {0, 31, 63, 127};
    if (!done) {
        for (int i = 0; i < 131; i++) {
            zc[i] = rot(CL_2PI * i / 131);
        }
        done = true;
    }
    float e = 0;
    for (int n = 0; n < 132; n++) {
        e += mag2(grid[3 + n / 12][n % 12]);
    }
    const float g = e > 0 ? 1 / e : 0;
    for (int pci = 0; pci < 504; pci++) {
        const int u = pci % 126 + 3;
        const uint8_t w = WALSH[pci / 126];
        cf part[4] = {{0, 0}, {0, 0}, {0, 0}, {0, 0}};
        for (int n = 0; n < 132; n++) {
            const int m = n % 131;
            const cf v = mul(grid[3 + n / 12][n % 12], zc[u * (m * (m + 1) / 2 % 131) % 131]);
            uint8_t row = (uint8_t)(n & w); /* its bits' parity, without the compiler's library */
            row ^= row >> 4;
            const bool minus = 0x6996 >> (row & 15) & 1;
            cf *p = &part[n & 3];
            *p = minus ? (cf){p->re - v.re, p->im - v.im} : csum(*p, v);
        }
        for (int q = 0; q < 4; q++) {
            cf s = part[0];
            for (int k = 1; k < 4; k++) { /* turned back by k q quarters */
                const cf a = part[k];
                switch (k * q & 3) {
                case 0:
                    s = csum(s, a);
                    break;
                case 1:
                    s = csum(s, (cf){-a.im, a.re});
                    break;
                case 2:
                    s = csum(s, (cf){-a.re, -a.im});
                    break;
                default:
                    s = csum(s, (cf){a.im, -a.re});
                    break;
                }
            }
            sum[pci][(q - turn) & 3] += mag2(s) * g;
        }
    }
}

/* ---- one subframe ---- */

#define TAPS   16
#define PHASES 128
static float s_sinc[PHASES + 1][TAPS];
static cf s_tw16[10]; /* sixteenths of a turn back */
#define LAGS 41 /* delays tried, as the turn from a carrier to the next */
static cf s_lag[LAGS][12];
static float lag_of(int s)
{
    return 0.0125f * (float)s - 0.25f;
}
static void tables(void)
{
    static bool done;
    if (done) {
        return;
    }
    for (int p = 0; p <= PHASES; p++) {
        float sum = 0;
        for (int i = 0; i < TAPS; i++) {
            const int from = i - (TAPS / 2 - 1);
            const float x = (float)from - (float)p / PHASES;
            const float w = cosf(x * (float)M_PI / (TAPS + 1));
            s_sinc[p][i] = (fabsf(x) < 1e-6f ? 1 : sinf(x * (float)M_PI) / (x * (float)M_PI)) * w * w;
            sum += s_sinc[p][i];
        }
        for (int i = 0; i < TAPS; i++) {
            s_sinc[p][i] /= sum;
        }
    }
    for (int i = 0; i < 10; i++) {
        s_tw16[i] = rot(-CL_2PI * i / 16);
    }
    for (int s = 0; s < LAGS; s++) {
        for (int k = 0; k < 12; k++) {
            s_lag[s][k] = rot(lag_of(s) * ((float)k - 5.5f));
        }
    }
    done = true;
}
/* x's sixteen samples' transform, in place, bin b at x[ORDER[b]]. */
static void dft16(cf *x)
{
    for (int k = 0; k < 4; k++) {
        const cf a = csum(x[k], x[k + 8]);
        const cf b = {x[k].re - x[k + 8].re, x[k].im - x[k + 8].im};
        const cf c = csum(x[k + 4], x[k + 12]);
        const cf d = {x[k + 4].im - x[k + 12].im, x[k + 12].re - x[k + 4].re}; /* by -j */
        x[k] = csum(a, c);
        x[k + 4] = mul(csum(b, d), s_tw16[k]);
        x[k + 8] = mul((cf){a.re - c.re, a.im - c.im}, s_tw16[2 * k]);
        x[k + 12] = mul((cf){b.re - d.re, b.im - d.im}, s_tw16[3 * k]);
    }
    for (int i = 0; i < 16; i += 4) {
        const cf a = csum(x[i], x[i + 2]);
        const cf b = {x[i].re - x[i + 2].re, x[i].im - x[i + 2].im};
        const cf c = csum(x[i + 1], x[i + 3]);
        const cf d = {x[i + 1].im - x[i + 3].im, x[i + 3].re - x[i + 1].re};
        x[i] = csum(a, c);
        x[i + 1] = csum(b, d);
        x[i + 2] = (cf){a.re - c.re, a.im - c.im};
        x[i + 3] = (cf){b.re - d.re, b.im - d.im};
    }
}
/* The twelve carriers of symbols from `first` on, at 240 kS/s: sixteen samples
 * a symbol, taken between those there are. */
static void grid_of(const int16_t *iq, double start, float off, int first, cf grid[14][12])
{
    static const uint8_t ORDER[12] = {0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14};
    static float x[2 * (CL_N_SUB + 2 * TAPS)];
    tables();
    /* From here on in single precision: the chip has no other in hardware. */
    const int whole = (int)floor(start) - TAPS;
    const float part = (float)(start - whole);
    const int skip = useful(first) * 25 / 192;
    for (int i = 2 * skip; i < 2 * (CL_N_SUB + 2 * TAPS); i++) {
        x[i] = (float)iq[2 * whole + i];
    }
    const float turn = off / CL_N_RATE;
    /* From a sample to the next, and half a carrier's spacing: the lowest is
     * five and a half below the middle. */
    const cf by = rot(-CL_2PI * turn * 25 / 24 + CL_2PI * 11 / 32);
    for (int l = first; l < 14; l++) {
        const float in = (float)useful(l) * (25.0f / 192);
        const float from = part + in;
        cf y[16];
        cf p = rot(-CL_2PI * turn * in);
        for (int m = 0; m < 16; m++) {
            const float t = from + (float)m * (25.0f / 24);
            const int i = (int)t;
            const float *h = s_sinc[(int)((t - (float)i) * PHASES + 0.5f)];
            const float *s = x + 2 * (i - (TAPS / 2 - 1));
            cf v = {0, 0};
            for (int k = 0; k < TAPS; k += 2, s += 4) {
                v.re += h[k] * s[0] + h[k + 1] * s[2];
                v.im += h[k] * s[1] + h[k + 1] * s[3];
            }
            y[m] = mul(v, p);
            p = mul(p, by);
        }
        dft16(y);
        for (int k = 0; k < 12; k++) {
            grid[l][k] = y[ORDER[k]];
        }
    }
}

/* ---- the search ---- */

typedef struct {
    float score;
    int phase, bin;
} peak_t;
/* The primary signal at one place, frame after frame: its share of the energy. */
static float npss_at(const int16_t *iq, int n, int phase, float off, float mr, float mi)
{
    float sum = 0;
    int frames = 0;
    const cf by = rot(-CL_2PI * off / CL_N_RATE);
    for (int a = phase; a + CORR <= n; a += CL_N_FRAME, frames++) {
        cf s = {0, 0};
        cf p = {1, 0};
        float e = 1e-9f;
        for (int i = 0; i < CORR; i++) {
            const cf v = {(float)iq[2 * (a + i)] - mr, (float)iq[2 * (a + i) + 1] - mi};
            s = csum(s, mul(mulc(v, s_ref[i]), p));
            p = mul(p, by);
            e += mag2(v);
        }
        sum += mag2(s) / e * CORR;
    }
    return frames ? sum / (float)frames : 0;
}
/* Closer than the search's steps. */
static void refine(const int16_t *iq, int n, float mr, float mi, float *off, float *at, float *score)
{
    float step = HOP * BIN / 2;
    int phase = (int)*at;
    float best = npss_at(iq, n, phase, *off, mr, mi);
    for (int round = 0; round < 4; round++, step /= 2) {
        for (int d = -1; d <= 1; d += 2) {
            const float s = npss_at(iq, n, phase, *off + (float)d * step, mr, mi);
            if (s > best) {
                best = s;
                *off += (float)d * step;
                break;
            }
        }
        for (int d = -1; d <= 1; d += 2) {
            const float s = phase + d >= 0 ? npss_at(iq, n, phase + d, *off, mr, mi) : 0;
            if (s > best) {
                best = s;
                phase += d;
                break;
            }
        }
    }
    const float a = sqrtf(phase ? npss_at(iq, n, phase - 1, *off, mr, mi) : 0);
    const float b = sqrtf(best);
    const float c = sqrtf(npss_at(iq, n, phase + 1, *off, mr, mi));
    const float d = a - 2 * b + c;
    *at = (float)phase + (d < 0 ? clipf(0.5f * (a - c) / d, 0.5f) : 0);
    *score = best;
}

static cf s_block[BLOCKS][FFT]; /* the samples' transforms, conjugate */
static float s_energy[FRAMES * CL_N_FRAME + 1]; /* up to each sample */
static float s_per[FRAMES * CL_N_FRAME]; /* one over the energy from each on, as long as the signal is */
/* Cuts the samples into blocks: how many. */
static int blocks_of(const int16_t *iq, int n, float mr, float mi)
{
    s_energy[0] = 0;
    for (int i = 0; i < n; i++) {
        /* From the burst's own mean, so a float holds the sum. */
        s_energy[i + 1] = s_energy[i] + mag2((cf){(float)iq[2 * i] - mr, (float)iq[2 * i + 1] - mi});
    }
    for (int i = 0; i + CORR <= n; i++) {
        const float e = s_energy[i + CORR] - s_energy[i];
        s_per[i] = e > 0 ? 1 / e : 0;
    }
    int blocks = 0;
    for (int from = 0; from <= n - CORR && blocks < BLOCKS; from += STEP, blocks++) {
        cf *x = s_block[blocks];
        for (int i = 0; i < FFT; i++) {
            const int k = from + i;
            x[i] = k < n ? (cf){(float)iq[2 * k] - mr, -((float)iq[2 * k + 1] - mi)} : (cf){0, 0};
        }
        cl_fft(x, FFT); /* of the conjugate: bin -k holds the signal's k, conjugate */
    }
    return blocks;
}
/* The primary signal at one frequency: its score at each place in a frame.
 * last: the last place with room for all of it. */
static void fold_at(int bin, int blocks, int last, float score[CL_N_FRAME])
{
    static cf work[FFT];
    static uint8_t count[CL_N_FRAME];
    const uint16_t *order = cl_fft_order(FFT);
    memset(score, 0, CL_N_FRAME * sizeof *score);
    memset(count, 0, sizeof count);
    for (int b = 0; b < blocks; b++) {
        for (int i = 0; i < FFT; i++) {
            const int k = order[i];
            work[i] = mul(s_block[b][-k & (FFT - 1)], s_ref_f[(k - bin) & (FFT - 1)]);
        }
        cl_fft_ordered(work, FFT);
        int p = b * STEP % CL_N_FRAME;
        for (int i = 0; i < STEP && b * STEP + i <= last; i++) {
            score[p] += mag2(work[i]) * s_per[b * STEP + i];
            count[p]++;
            p = p + 1 < CL_N_FRAME ? p + 1 : 0;
        }
    }
    for (int p = 0; p < CL_N_FRAME; p++) {
        score[p] *= count[p] ? CORR / ((float)FFT * FFT * (float)count[p]) : 0;
    }
}
/* Into the list, strongest first: one for each place, whatever its frequency,
 * since the signal answers beside both. How many there are then. */
static int peak_put(peak_t *peak, int peaks, peak_t x)
{
    if (x.score < NOISE || (peaks == PEAKS && x.score <= peak[PEAKS - 1].score)) {
        return peaks;
    }
    int at = 0;
    while (at < peaks && abs(peak[at].phase - x.phase) > 12 &&
           abs(peak[at].phase - x.phase) < CL_N_FRAME - 12) {
        at++;
    }
    if (at < peaks && peak[at].score >= x.score) {
        return peaks;
    }
    if (at == peaks && peaks < PEAKS) {
        peaks++;
    } else if (at == peaks) {
        at--;
    }
    for (; at && peak[at - 1].score < x.score; at--) {
        peak[at] = peak[at - 1];
    }
    peak[at] = x;
    return peaks;
}
/* The secondary signal of the primary at h->at and h->off: which cell, and
 * which frame. How well it fits. */
static float nsss_of(const int16_t *iq, int n, cl_nb_hit_t *h)
{
    static float sum[2][504][4];
    static cf grid[14][12];
    int seen[2] = {0, 0};
    float best = 0;
    memset(sum, 0, sizeof sum);
    for (int f = -1; f < FRAMES; f++) {
        const double a = h->at + f * CL_N_FRAME + 9.0 * CL_N_SUB;
        if (a < CL_N_PAD || a + CL_N_SUB + CL_N_PAD > n) {
            continue;
        }
        grid_of(iq, a, h->off, 3, grid);
        nsss_add((const cf(*)[12])grid, (f + 1) >> 1, sum[f & 1]);
        seen[f & 1]++;
    }
    for (int i = 0; i < 2 * 504 * 4; i++) {
        const int odd = i / (504 * 4);
        const int pci = i / 4 % 504;
        const int q = i & 3;
        const float v = seen[odd] ? sum[odd][pci][q] / (float)seen[odd] : 0;
        if (v > best) {
            best = v;
            h->pci = pci;
            /* Frame f, of that parity, has turn (f + 1) / 2 + q. */
            const int f = odd ? -1 : 0;
            h->frame = (2 * (q + ((f + 1) >> 1)) - f) & 7;
        }
    }
    return best;
}
int cl_nb_find(const int16_t *iq, int n, const float *mid, int mids, float span, cl_nb_hit_t *out, int max)
{
    static float score[CL_N_FRAME];
    float mr;
    float mi;
    ref_make();
    if (n > FRAMES * CL_N_FRAME) {
        n = FRAMES * CL_N_FRAME;
    }
    cl_mean(iq, n, &mr, &mi);
    const int blocks = blocks_of(iq, n, mr, mi);
    peak_t peak[PEAKS];
    int peaks = 0;
    int tried = INT_MIN; /* the last one: where the stretches overlap, once is enough */
    const int edge = span > 0 ? (int)(span / BIN / HOP) + 1 : 0;
    for (int j = 0; j < mids * (2 * edge + 1); j++) {
        const int bin = (int)lrintf(mid[j / (2 * edge + 1)] / BIN) + (j % (2 * edge + 1) - edge) * HOP;
        if (tried != INT_MIN && bin < tried + HOP) {
            continue;
        }
        tried = bin;
        fold_at(bin, blocks, n - CORR, score);
        for (int p = 0; p < CL_N_FRAME; p++) {
            peaks = peak_put(peak, peaks, (peak_t){score[p], p, bin});
        }
    }
    int found = 0;
    for (int i = 0; i < peaks && found < max; i++) {
        float off = (float)peak[i].bin * BIN;
        float at = (float)peak[i].phase;
        cl_nb_hit_t h = {0};
        /* A strong one answers beside its place too, at other frequencies. */
        if (found && fabsf(off - out[0].off) > ALIKE) {
            continue;
        }
        refine(iq, n, mr, mi, &off, &at, &h.score);
        h.off = off;
        /* From symbol 3's prefix in subframe 5 to the frame. */
        h.at = at - (useful(3) - 9) * (double)CL_N_RATE / 1.92e6 - 5.0 * CL_N_SUB;
        bool there = nsss_of(iq, n, &h) < SURE;
        for (int k = 0; k < found; k++) {
            there |= out[k].pci == h.pci;
        }
        if (!there) {
            out[found++] = h;
        }
    }
    return found;
}

/* ---- pilots and channel (10.2.6) ---- */

void cl_nb_start(cl_nb_rx_t *c, int pci, float off)
{
    memset(c, 0, sizeof *c);
    c->pci = pci;
    c->off = off;
}
/* Port p's pilots of a subframe: two in each of symbols 5, 6, 12 and 13. */
static int pilot_at(int pci, int port, int i)
{
    const int v = (i >> 1 & 1) == port ? 0 : 3;
    return 6 * (i & 1) + (v + pci % 6) % 6;
}
static const uint8_t PILOT_SYMBOL[4] = {5, 6, 12, 13};

void cl_nb_sub(cl_nb_rx_t *c, const int16_t *iq, double start, int sub)
{
    grid_of(iq, start, c->off, 0, c->grid);
    if (!(c->have >> sub & 1)) {
        for (int j = 0; j < 4; j++) {
            const int ns = 2 * sub + (j >> 1);
            const int l = 5 + (j & 1);
            gold_t g =
                cl_gold(1024u * (uint32_t)(7 * (ns + 1) + l + 1) * (2u * (uint32_t)c->pci + 1) + 2u * (uint32_t)c->pci + 1);
            for (int i = 0; i < 218; i++) {
                gold_bit(&g);
            }
            c->pilot[sub][2 * j] = qp(&g);
            c->pilot[sub][2 * j + 1] = qp(&g);
        }
        c->have |= (uint16_t)(1u << sub);
    }
    float noise = 0;
    float power = 0;
    float lag = 0;
    float lag_w = 0;
    cf slot = {0, 0}; /* the second half against the first */
    for (int port = 0; port < 2; port++) {
        cf h[8];
        int at[8]; /* their carriers */
        for (int i = 0; i < 8; i++) {
            at[i] = pilot_at(c->pci, port, i);
            h[i] = mulc(c->grid[PILOT_SYMBOL[i >> 1]][at[i]], c->pilot[sub][i]);
        }
        /* One delay for them all, then their mean. */
        float best = -1;
        float turn = 0;
        cf mean = {0, 0};
        int middle = 0;
        /* Every fourth, and then those around the best of them. */
        for (int i4 = 0; i4 < LAGS / 4 + 1 + 6; i4++) {
            const int by = i4 - (LAGS / 4 + 1);
            const int s = by < 0 ? 4 * i4 : middle + by - (by < 3 ? 3 : 2);
            if (s < 0 || s >= LAGS) {
                continue;
            }
            cf m = {0, 0};
            for (int i = 0; i < 8; i++) {
                m = csum(m, mulc(h[i], s_lag[s][at[i]]));
            }
            if (mag2(m) > best) {
                best = mag2(m);
                middle = by < 0 ? s : middle;
                turn = lag_of(s);
                mean = (cf){m.re / 8, m.im / 8};
            }
        }
        cf half[2] = {{0, 0}, {0, 0}};
        for (int i = 0; i < 8; i++) {
            const cf v = mul(h[i], rot(-turn * ((float)at[i] - 5.5f)));
            noise += mag2((cf){v.re - mean.re, v.im - mean.im}) / 14;
            half[i >> 2] = csum(half[i >> 2], v);
        }
        for (int i = 0; i < 12; i++) {
            const float a = turn * ((float)i - 5.5f);
            c->chan[port][i] = mul(mean, (cf){cosf(a), sinf(a)});
        }
        slot = csum(slot, mulc(half[1], half[0]));
        lag += turn * mag2(mean);
        lag_w += mag2(mean);
        power += mag2(mean);
    }
    c->noise = noise + 1e-9f;
    c->snr = 10 * log10f(power / c->noise + 1e-6f);
    /* The carrier's part of all that came: sixteen samples add up in each
     * element, and the mean of eight pilots keeps an eighth of the noise. */
    float all = 1e-9f;
    const int16_t *s = iq + 2 * (int)start;
    for (int i = 0; i < 2 * CL_N_SUB; i++) {
        all += (float)s[i] * (float)s[i];
    }
    const float own = power - c->noise / 4;
    c->share = own > 0 ? own * 12 / 256 / (all / CL_N_SUB) : 0;
    /* A later start turns the carriers the other way. */
    c->late = lag_w > 0 ? -lag / lag_w / (float)CL_2PI / 15000 * CL_N_RATE : 0;
    if (c->snr > 0) { /* half a millisecond between them */
        c->off += clipf(atan2f(slot.im, slot.re) / (float)CL_2PI * 2000, 200) * 0.1f;
    }
}

/* The soft bits of the elements given, sent as from one antenna or two
 * (36.211 6.3.3.2, 6.3.4.3). turn: each one's quarter turns, or NULL. */
static int soft(const cl_nb_rx_t *c, const uint8_t (*re)[2], int n, bool two, const uint8_t *turn, float *out)
{
    const int ports = two ? 2 : 1;
    const float g = 1 / c->noise;
    const cf *a = c->chan[0];
    const cf *b = c->chan[1];
    cf r[2] = {{0, 0}, {0, 0}};
    int m = 0;
    for (int i = 0; i + (ports == 2) < n; i += ports) {
        for (int j = 0; j < ports; j++) {
            cf v = c->grid[re[i + j][0]][re[i + j][1]];
            for (int q = turn ? turn[i + j] : 0; q; q--) {
                v = (cf){v.im, -v.re};
            }
            r[j] = v;
        }
        const int k = re[i][1];
        cf d[2] = {{0, 0}, {0, 0}};
        if (ports == 1) {
            d[0] = mulc(r[0], a[k]);
        } else {
            const cf y = mulc(b[k], r[1]);
            const cf z = mulc(b[k], r[0]);
            const cf p = mulc(r[0], a[k]);
            const cf q = mulc(r[1], a[k]);
            d[0] = (cf){p.re + y.re, p.im + y.im};
            d[1] = (cf){q.re - z.re, q.im - z.im};
        }
        for (int j = 0; j < ports; j++) {
            out[m++] = d[j].re * g;
            out[m++] = d[j].im * g;
        }
    }
    return m;
}
/* The elements a channel uses, in order. crs: 4G's pilots left out. */
static int elements(int pci, int first, int ports, int crs, uint8_t (*re)[2])
{
    int n = 0;
    for (int l = first; l < 14; l++) {
        const int in = l % 7;
        const bool nrs = in >= 5;
        const bool four_g = crs && (in == 0 || in == 4 || (in == 1 && crs == 4));
        for (int k = 0; k < 12; k++) {
            const int d = (k - pci % 6 + 12) % 6;
            if (nrs && (ports == 2 ? d % 3 == 0 : d == (in == 5 ? 0 : 3))) {
                continue;
            }
            /* One 4G antenna's are in every sixth; the rest of ours stay out of it. */
            if (four_g && (crs > 1 ? d % 3 == 0 : d == (in == 0 ? 0 : 3))) {
                continue;
            }
            re[n][0] = (uint8_t)l;
            re[n][1] = (uint8_t)k;
            n++;
        }
    }
    return n;
}

/* ---- the MIB: subframe 0, eight times over in 80 ms, 640 ms the whole (10.2.4) ---- */

#define MIB_FRAMES 72
#define MIB_K      50
static struct {
    int count;     /* frames taken, the newest at (count - 1) % MIB_FRAMES */
    int first;     /* the first one's count */
    uint8_t there[MIB_FRAMES];
    float v[MIB_FRAMES][2][2][200]; /* scrambled both ways, as from one or two antennas */
} s_mib;
void cl_nb_mib_begin(void)
{
    memset(&s_mib, 0, sizeof s_mib);
}
/* What the bits say, if they can be a MIB's; b: the block they ended in. */
static bool mib_parse(const uint8_t *m, int b, cl_nb_mib_t *out)
{
    const cl_nb_place_t place = (cl_nb_place_t)cl_bits(m + 16, 2);
    out->place = place;
    out->sib1 = (int)cl_bits(m + 6, 4);
    out->frame = (int)(cl_bits(m + 4, 2) * 1024 + cl_bits(m, 4) * 64) + 8 * b + 7;
    if (place == CL_NB_GUARD || place == CL_NB_INBAND) {
        out->raster = (int)cl_bits(m + (place == CL_NB_GUARD ? 18 : 19), 2) * 5000 - 7500;
    }
    if (place == CL_NB_SAME) {
        out->crs = out->ports;
    } else if (place == CL_NB_INBAND) {
        out->crs = m[18] ? 4 : out->ports;
    }
    /* The rest are spare, and sent as zeros: sixteen check bits pass by chance
     * too often for the many ways tried. */
    return out->sib1 <= 11 && !cl_bits(m + 27, 7);
}
/* The blocks up to the frame at `end` as the TTI's first b + 1, sent one way. */
static bool mib_try(const uint8_t *flip, int end, int b, bool r14, bool two, cl_nb_mib_t *out)
{
    float acc[3 * MIB_K] = {0};
    uint8_t m[MIB_K];
    for (int k = 0; k <= end && k < 8 * (b + 1); k++) {
        const int from = 200 * (b - k / 8);
        const float *v = s_mib.v[end - k][r14][two];
        for (int i = 0; i < 200 && s_mib.there[end - k]; i++) {
            acc[(from + i) % (3 * MIB_K)] += flip[from + i] ? -v[i] : v[i];
        }
    }
    if (cl_conv_msg(acc, 3 * MIB_K, MIB_K - 16, m) != (two ? 0xffff : 0)) {
        return false;
    }
    cl_nb_mib_t x = {.ports = two ? 2 : 1, .r14 = r14};
    if (!mib_parse(m, b, &x)) {
        return false;
    }
    *out = x;
    return true;
}
bool cl_nb_mib_add(cl_nb_rx_t *c, int frame, cl_nb_mib_t *out)
{
    uint8_t re[132][2];
    const int n = elements(c->pci, 3, 2, 4, re);
    if (!s_mib.count) {
        s_mib.first = frame;
    }
    const int at = frame - s_mib.first;
    if (at < 0 || n != 100) {
        return false;
    }
    if (at >= MIB_FRAMES) { /* none of it was read: from here again */
        cl_nb_mib_begin();
        s_mib.first = frame;
        return cl_nb_mib_add(c, frame, out);
    }
    /* Release 14 turns each element by the frame. */
    uint8_t turn[100];
    const uint32_t f = (uint32_t)frame & 7;
    gold_t g = cl_gold((((uint32_t)c->pci + 1) * (f + 1) * (f + 1) * (f + 1) * 512 + (uint32_t)c->pci) & 0x7fffffff);
    for (int i = 0; i < 100; i++) {
        static const uint8_t QUARTER[4] = {0, 2, 1, 3}; /* 1, -1, j, -j */
        const int a = gold_bit(&g);
        turn[i] = QUARTER[a << 1 | gold_bit(&g)];
    }
    for (int r14 = 0; r14 < 2; r14++) {
        for (int p = 0; p < 2; p++) {
            soft(c, re, n, p == 1, r14 ? turn : NULL, s_mib.v[at][r14][p]);
        }
    }
    s_mib.there[at] = 1;
    s_mib.count++;
    if ((frame & 7) != 7) {
        return false;
    }
    gold_t whole = cl_gold((uint32_t)c->pci);
    static uint8_t flip[1600];
    for (int i = 0; i < 1600; i++) {
        flip[i] = (uint8_t)gold_bit(&whole);
    }
    /* The block just ended is the TTI's b-th; those before it are of the same
     * one as far back as its start. */
    for (int i = 0; i < 8 * 4; i++) {
        if (mib_try(flip, at, i >> 2, !(i & 2), !(i & 1), out)) {
            return true;
        }
    }
    return false;
}

/* ---- the messages ---- */

bool cl_nb_is_sib1(const cl_nb_mib_t *mib, int pci, int frame, int sub, bool *first)
{
    /* 36.213 tables 16.4.1.3-3 and -4: 4, 8 or 16 repeats in 256 frames. */
    const int n = 4 << mib->sib1 % 3;
    static const uint8_t WAYS[3] = {4, 2, 2}; /* starts there are, */
    static const uint8_t APART[3] = {16, 16, 1};
    const int start = pci % WAYS[mib->sib1 % 3] * APART[mib->sib1 % 3];
    const int in = ((frame & 255) - start + 256) % (256 / n);
    *first = sub == 4 && in == 0;
    return sub == 4 && in < 16 && !(in & 1);
}
bool cl_nb_is_data(const cl_nb_mib_t *mib, const cl_nb_sched_t *s, int pci, int frame, int sub)
{
    bool first;
    if (sub == 0 || sub == 5 || (sub == 9 && !(frame & 1)) || cl_nb_is_sib1(mib, pci, frame, sub, &first)) {
        return false;
    }
    return !s->map_len || s->map >> ((frame * 10 + sub) % s->map_len) & 1;
}
bool cl_nb_is_si(const cl_nb_sched_t *s, int which, int frame)
{
    const int in = ((frame - s->offset - which * s->window) % s->si[which].period + s->si[which].period) %
                   s->si[which].period;
    return in < s->window && in % s->si[which].every == 0;
}

static void msg_begin(cl_nb_msg_t *m, const cl_nb_mib_t *mib, int bits, int first)
{
    memset(m, 0, sizeof *m);
    m->bits = bits;
    m->first = first;
    m->crs = mib->crs;
    m->ports = mib->ports;
    m->r14 = mib->r14;
}
bool cl_nb_msg_sib1(cl_nb_msg_t *m, const cl_nb_mib_t *mib)
{
    static const uint16_t BITS[4] = {208, 328, 440, 680};
    if (mib->sib1 > 11) {
        return false;
    }
    msg_begin(m, mib, BITS[mib->sib1 / 3], mib->place <= CL_NB_INBAND ? 3 : 0);
    m->subs = 8;
    return true;
}
void cl_nb_msg_si(cl_nb_msg_t *m, const cl_nb_mib_t *mib, const cl_nb_sched_t *s, int which)
{
    msg_begin(m, mib, s->si[which].bits, mib->place <= CL_NB_INBAND ? s->control : 0);
    m->subs = m->bits <= 120 ? 2 : 8;
}
void cl_nb_msg_cut(cl_nb_msg_t *m)
{
    m->got = 0;
}
bool cl_nb_msg_add(cl_nb_msg_t *m, cl_nb_rx_t *c, int frame, int sub, uint8_t *out)
{
    static uint8_t re[168][2];
    static float v[336];
    if (!m->got) {
        const uint32_t nf = (uint32_t)frame % 1024;
        m->seed = m->r14 ? (0xffffu << 15) + ((uint32_t)c->pci + 1) * (nf % 61 + 1)
                         : (0xffffu << 14) + (nf % 2 << 13) + ((uint32_t)sub << 9) + (uint32_t)c->pci;
        m->g = cl_gold(m->seed & 0x7fffffff);
        m->at = 0;
    }
    const int n = elements(c->pci, m->first, m->ports, m->crs, re);
    const int e = soft(c, re, n, m->ports == 2, NULL, v);
    const int len = 3 * (m->bits + 24);
    for (int i = 0; i < e; i++) {
        m->acc[m->at] += gold_bit(&m->g) ? -v[i] : v[i];
        if (++m->at == len) {
            m->at = 0;
        }
    }
    if (++m->got < m->subs) {
        return false;
    }
    m->got = 0;
    m->repeats++;
    static uint8_t b[CL_NB_SOFT];
    if (!cl_conv(m->acc, len, m->bits + 24, b) ||
        cl_crc(b, m->bits, 0x864CFB, 24, 0) != cl_bits(b + m->bits, 24)) {
        return false;
    }
    memcpy(out, b, (size_t)m->bits);
    return true;
}
