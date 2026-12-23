#include "dr_rx.h"

#include <stddef.h>
#include <string.h>

#include "dr_dsp.h"

#define CARRIERS 600
#define SYMBOL   1067 /* samples of an OFDM symbol: 1066.67 */
#define ROOT_1   600  /* the Zadoff-Chu roots, over 601 */
#define ROOT_2   147

static int16_t s_ref1[2 * SYMBOL];
static int16_t s_ref2[2 * SYMBOL];
static float s_energy1, s_energy2;

/* The circle in 6400 steps: a carrier's turn in a sample is 6 of them, and
 * the chirps of the transform below land on them too. No doubles, which the
 * P4 has only in software, where there are many to take. */
#define CIRCLE 6400
static cf s_circle[CIRCLE];
static cf step(int32_t n)
{
    n %= CIRCLE;
    return s_circle[n < 0 ? n + CIRCLE : n];
}

/* Carrier m's value in a reference symbol, m from the lowest. */
static cf zadoff(int root, int m)
{
    const int n = m < CARRIERS / 2 ? m : m - CARRIERS;
    return turn(-(double)((int64_t)root * n * (n + 1) % 1202) / 1202);
}
static int carrier(int m) /* the one at 0 Hz is not used */
{
    return m < CARRIERS / 2 ? m - CARRIERS / 2 : m - CARRIERS / 2 + 1;
}

/* ------------------------------------------------------------------ search */

/* The search runs on the centre 4 MHz, a quarter of the samples: its
 * transforms are short enough for the cache. */
#define Q     (DR_BURST / 4)
#define Q_REF (SYMBOL / 4 + 1)
#define TOPS  3 /* places measured on every sample */
#define FIRST_MIN .05f
static const int8_t FIR[16] = {-1, -2, -2, 1, 7, 15, 22, 27, 27, 22, 15, 7, 1, -2, -2, -1};
static cf s_template[Q];

static float reference(int root, int16_t *out, cf *wave)
{
    memset(wave, 0, SYMBOL * sizeof *wave);
    for (int m = 0; m < CARRIERS; m++) {
        const cf c = zadoff(root, m);
        const int k = carrier(m);
        for (int i = 0; i < SYMBOL; i++) {
            const cf p = mul(c, step(6 * k * i)); /* 15 kHz at 16 MS/s */
            wave[i].re += p.re;
            wave[i].im += p.im;
        }
    }
    float e = 0;
    for (int i = 0; i < SYMBOL; i++) {
        out[2 * i] = (int16_t)lrintf(wave[i].re * 4);
        out[2 * i + 1] = (int16_t)lrintf(wave[i].im * 4);
        e += (float)out[2 * i] * out[2 * i] + (float)out[2 * i + 1] * out[2 * i + 1];
    }
    return e;
}
static void references(void)
{
    static cf wave[SYMBOL];
    if (s_energy1 > 0) {
        return;
    }
    for (int i = 0; i < CIRCLE; i++) {
        s_circle[i] = turn((double)i / CIRCLE);
    }
    s_energy2 = reference(ROOT_2, s_ref2, wave);
    s_energy1 = reference(ROOT_1, s_ref1, wave);
    for (int i = 0; i < Q_REF; i++) {
        for (int f = 0; f < 16; f++) {
            const int j = 4 * i + f - 6;
            if (j >= 0 && j < SYMBOL) {
                s_template[i].re += (float)FIR[f] * wave[j].re;
                s_template[i].im += (float)FIR[f] * wave[j].im;
            }
        }
    }
    dr_fft(s_template, Q);
}

/* |<x, ref>|^2 over both energies, for the samples from `at` on: 1 is the
 * reference and nothing else. Whole numbers: a sample has ten bits. */
static float match(const int16_t *iq, int at, int mr, int mi, const int16_t *ref, float energy)
{
    if (at < 0 || at + SYMBOL > DR_BURST) {
        return 0;
    }
    const int16_t *p = iq + 2 * (ptrdiff_t)at;
    float re = 0;
    float im = 0;
    float e = 1;
    for (int i = 0; i < SYMBOL;) {
        int32_t a = 0;
        int32_t b = 0;
        int32_t c = 0;
        const int end = i + 32 < SYMBOL ? i + 32 : SYMBOL;
        for (; i < end; i++) {
            const int32_t x = p[2 * i] - mr;
            const int32_t y = p[2 * i + 1] - mi;
            const int32_t u = ref[2 * i];
            const int32_t v = ref[2 * i + 1];
            a += x * u + y * v;
            b += y * u - x * v;
            c += x * x + y * y;
        }
        re += (float)a;
        im += (float)b;
        e += (float)c;
    }
    return (re * re + im * im) / (e * energy);
}

static void mean(const int16_t *iq, int *mr, int *mi)
{
    int32_t r = 0;
    int32_t i = 0;
    for (int n = 0; n < DR_BURST; n++) {
        r += iq[2 * n];
        i += iq[2 * n + 1];
    }
    *mr = (int)(r / DR_BURST);
    *mi = (int)(i / DR_BURST);
}

/* Eight symbols, as the newer frames have; the older ones' ninth comes first
 * and carries nothing. The references are the third and the fifth. */
#define SYMBOLS 8
#define SHORT_CP 72 /* samples at 15.36 MS/s */
#define EARLY    12 /* how far inside its prefix a symbol's window opens */
#define PER      (16.0 / 15.36)

/* Where symbol l's useful part starts from the third's, in our samples. The
 * last one's prefix is 8 longer. */
static double symbol_at(int l)
{
    return ((l - 2) * (1024 + SHORT_CP) + (l == SYMBOLS - 1 ? 8 : 0)) * PER;
}

/* The fraction of a carrier the frame is off by, from the prefixes: each is
 * its symbol's end again. */
static double offset(const int16_t *iq, int mr, int mi, int at)
{
    double re = 0;
    double im = 0;
    for (int l = 0; l < SYMBOLS; l++) {
        const int a = at + (int)floor(symbol_at(l) + .5) - SYMBOL * SHORT_CP / 1024 + 6;
        for (int i = a; i < a + 62; i++) {
            if (i < 0 || i + SYMBOL >= DR_BURST) {
                continue;
            }
            const double p = iq[2 * i] - mr;
            const double q = iq[2 * i + 1] - mi;
            const double r = iq[2 * (i + SYMBOL)] - mr;
            const double s = iq[2 * (i + SYMBOL) + 1] - mi;
            re += p * r + q * s;
            im += p * s - q * r;
        }
    }
    return atan2(im, re) / (2 * 3.14159265358979) * DR_RATE / SYMBOL;
}

/* The second reference's match with `hz` taken out: off by a carrier it is not
 * where it should be, and off by half of one it is nowhere. */
static float match_off(const int16_t *iq, int at, int mr, int mi, double hz)
{
    static cf x[SYMBOL];
    if (at < 6 || at + 6 + SYMBOL > DR_BURST) {
        return 0;
    }
    const cf by = turn(hz / DR_RATE);
    cf w = {1, 0};
    for (int i = 0; i < SYMBOL; i++) { /* the reference, turned as the frame is */
        x[i] = mul((cf){s_ref2[2 * i], s_ref2[2 * i + 1]}, w);
        w = i % 64 == 63 ? turn(hz * (i + 1) / DR_RATE) : mul(w, by);
    }
    float best = 0;
    for (int d = -6; d <= 6; d++) {
        const int16_t *p = iq + 2 * (ptrdiff_t)(at + d);
        cf c = {0, 0};
        float e = 1;
        for (int i = 0; i < SYMBOL; i++) {
            const cf v = {(float)(p[2 * i] - mr), (float)(p[2 * i + 1] - mi)};
            const cf q = mulc(v, x[i]);
            c.re += q.re;
            c.im += q.im;
            e += mag2(v);
        }
        const float m = mag2(c) / (e * s_energy2);
        best = m > best ? m : best;
    }
    return best;
}

/* The best few places of the quarter-rate correlation x, apart from each other. */
static void tops(const cf *x, const float *energy, int at[TOPS])
{
    float best[TOPS] = {0};
    for (int k = 0; k < TOPS; k++) {
        at[k] = -1;
    }
    for (int b = 0; 8 * b + Q_REF <= Q; b++) {
        float e = 1;
        for (int k = b; k <= b + Q_REF / 8 && k < Q / 8; k++) {
            e += energy[k];
        }
        for (int i = 8 * b; i < 8 * b + 8; i++) {
            const float m = mag2(x[i]) / e;
            int k = 0;
            while (k < TOPS && (at[k] < 0 || i - at[k] >= 12)) {
                k++;
            }
            if (k == TOPS) {
                k = 0;
                for (int j = 1; j < TOPS; j++) {
                    k = best[j] < best[k] ? j : k;
                }
            }
            if (m > best[k]) {
                best[k] = m;
                at[k] = i;
            }
        }
    }
}

void dr_find(const int16_t *iq, dr_found_t *f)
{
    static cf x[Q];
    static float energy[Q / 8]; /* of eight quarter-rate samples each */
    int mr;
    int mi;
    int at[TOPS];
    references();
    mean(iq, &mr, &mi);
    for (int i = 0; i < Q; i++) {
        int32_t a = 0;
        int32_t b = 0;
        for (int k = 0; k < 16; k++) {
            const int j = 4 * i + k - 6;
            if (j >= 0 && j < DR_BURST) {
                a += FIR[k] * (iq[2 * j] - mr);
                b += FIR[k] * (iq[2 * j + 1] - mi);
            }
        }
        x[i] = (cf){(float)a, (float)b};
    }
    for (int i = 0; i < Q / 8; i++) {
        energy[i] = 0;
        for (int k = 0; k < 8; k++) {
            energy[i] += mag2(x[8 * i + k]);
        }
    }
    dr_fft(x, Q);
    for (int k = 0; k < Q; k++) {
        const cf p = mulc(x[k], s_template[k]);
        x[k] = (cf){p.re, -p.im}; /* conjugated, so the forward transform is the inverse */
    }
    dr_fft(x, Q);
    tops(x, energy, at);
    *f = (dr_found_t){0};
    for (int k = 0; k < TOPS; k++) {
        for (int d = -5; at[k] >= 0 && d <= 5; d++) {
            const float m = match(iq, 4 * at[k] + d, mr, mi, s_ref1, s_energy1);
            if (m > f->first) {
                f->first = m;
                f->at = 4 * at[k] + d;
            }
        }
    }
    if (f->first <= FIRST_MIN) {
        return;
    }
    /* Two crystals are up to 30 kHz apart here. The first reference hardly
     * minds; the prefixes give what is over a whole number of carriers, and
     * the second reference, two symbols later, that number. */
    const double fraction = offset(iq, mr, mi, f->at);
    for (int k = -2; k <= 2; k++) {
        const float m = match_off(iq, f->at + 2283, mr, mi, fraction + k * 15e3);
        if (m > f->second) {
            f->second = m;
            f->hz = (float)(fraction + k * 15e3);
        }
    }
    /* Off by a carrier, the first one matches best 1.78 samples late. */
    f->at -= (int32_t)lrintf(f->hz * (float)(16 / 9.0 / 15e3));
}
bool dr_is_frame(const dr_found_t *f)
{
    return f->first > FIRST_MIN && f->second > .03f;
}

/* -------------------------------------------------------------- demodulation */

/* Bluestein's transform: a symbol is not a power of two long at this rate. */
#define CHIRP 2048
#define SPAN  (CARRIERS + 1)
static cf s_chirp[CHIRP];
static void chirp(void)
{
    static bool ready;
    if (ready) {
        return;
    }
    for (int n = 0; n < SYMBOL; n++) {
        if (n < SPAN) {
            s_chirp[n] = step(3 * n * n);
        }
        if (n) {
            s_chirp[CHIRP - n] = step(3 * n * n);
        }
    }
    dr_fft(s_chirp, CHIRP);
    ready = true;
}
/* The 600 carriers of the symbol whose window opens at `start` samples, `hz`
 * taken out. False when the burst does not hold it. */
static bool symbol(const int16_t *iq, int mr, int mi, double start, double hz, cf out[CARRIERS])
{
    static cf x[CHIRP];
    const int from = (int)ceil(start);
    if (start < 0 || from + SYMBOL > DR_BURST) {
        return false;
    }
    chirp();
    memset(x, 0, sizeof x);
    const cf by = turn(-hz / DR_RATE);
    cf back = {1, 0};
    for (int n = 0; n < SYMBOL; n++) {
        const cf s = {(float)(iq[2 * (from + n)] - mr), (float)(iq[2 * (from + n) + 1] - mi)};
        if (n % 64 == 0) {
            back = turn(-hz * n / DR_RATE);
        }
        x[n] = mul(mul(s, back), step(6 * (CARRIERS / 2) * n - 3 * n * n));
        back = mul(back, by);
    }
    dr_fft(x, CHIRP);
    for (int k = 0; k < CHIRP; k++) {
        const cf p = mul(x[k], s_chirp[k]);
        x[k] = (cf){p.re, -p.im};
    }
    dr_fft(x, CHIRP);
    /* What the window's rounding to a sample and the offset turned it by. */
    const double late = (from - start) * 3.0 / 3200;
    const double base = -hz * from / DR_RATE;
    for (int m = 0; m < CARRIERS; m++) {
        const int k = carrier(m);
        const int i = k + CARRIERS / 2;
        const cf p = {x[i].re, -x[i].im};
        out[m] = mul(p, mul(turn(base - k * late), step(-3 * i * i)));
    }
    return true;
}

/* The channel at every carrier from a reference symbol: the delay out, a
 * moving mean, the delay back. */
#define SMOOTH 6
static void channel(const cf *y, int root, cf *h)
{
    static cf g[CARRIERS];
    cf d = {0, 0};
    for (int m = 0; m < CARRIERS; m++) {
        g[m] = mulc(y[m], zadoff(root, m));
        if (m) {
            const cf p = mulc(g[m], g[m - 1]);
            d.re += p.re;
            d.im += p.im;
        }
    }
    const double slope = atan2f(d.im, d.re) / (2 * DR_PI);
    for (int m = 0; m < CARRIERS; m++) {
        g[m] = mul(g[m], turn(-slope * m));
    }
    cf run = {0, 0};
    int n = 0;
    for (int m = -SMOOTH; m < CARRIERS; m++) {
        if (m + SMOOTH < CARRIERS) {
            run.re += g[m + SMOOTH].re;
            run.im += g[m + SMOOTH].im;
            n++;
        }
        if (m - SMOOTH - 1 >= 0) {
            run.re -= g[m - SMOOTH - 1].re;
            run.im -= g[m - SMOOTH - 1].im;
            n--;
        }
        if (m >= 0) {
            h[m] = mul((cf){run.re / (float)n, run.im / (float)n}, turn(slope * m));
        }
    }
}

/* The channel as each reference sees it, `hz` taken out, and in *turned how
 * far it turns from one to the other. */
static bool look_through(const int16_t *iq, int mr, int mi, double at, double hz, cf *y, cf *h1, cf *h2, cf *turned)
{
    if (!symbol(iq, mr, mi, at + symbol_at(2), hz, y) ||
        !symbol(iq, mr, mi, at + symbol_at(4), hz, h2)) {
        return false;
    }
    static cf y2[CARRIERS];
    memcpy(y2, h2, sizeof y2);
    channel(y, ROOT_1, h1);
    channel(y2, ROOT_2, h2);
    cf c = {0, 0};
    for (int m = 0; m < CARRIERS; m++) {
        const cf p = mulc(h2[m], h1[m]);
        c.re += p.re;
        c.im += p.im;
    }
    const float n = sqrtf(mag2(c)) + 1e-20f;
    *turned = (cf){c.re / n, c.im / n};
    return true;
}

bool dr_demod(const int16_t *iq, const dr_found_t *f, float soft[DR_SOFT], float *snr_db)
{
    static cf y[CARRIERS];
    static cf h1[CARRIERS];
    static cf h2[CARRIERS];
    static const uint8_t DATA[6] = {0, 1, 3, 5, 6, 7};
    int mr;
    int mi;
    cf turned = {1, 0};
    mean(iq, &mr, &mi);
    const double at = f->at - EARLY * PER;
    const double hz = f->hz;
    if (!look_through(iq, mr, mi, at, hz, y, h1, h2, &turned)) {
        return false;
    }
    float noise = 1e-20f;
    float signal = 0;
    const float half = atan2f(turned.im, turned.re) / (4 * DR_PI); /* turns a symbol */
    for (int m = 0; m < CARRIERS; m++) {
        const cf p = mul(h1[m], zadoff(ROOT_1, m));
        noise += mag2((cf){y[m].re - p.re, y[m].im - p.im});
        signal += mag2(h1[m]);
        const cf q = mulc(h2[m], turned); /* the mean of both, as the first sees it */
        h1[m] = (cf){(h1[m].re + q.re) / 2, (h1[m].im + q.im) / 2};
    }
    *snr_db = 10 * log10f(signal / noise + 1e-3f);
    float sum = 1e-20f;
    int n = 0;
    for (int d = 0; d < 6; d++) {
        const bool here = symbol(iq, mr, mi, at + symbol_at(DATA[d]), hz, y);
        const cf back = turn(-(double)half * (DATA[d] - 2));
        for (int m = 0; m < CARRIERS; m++) {
            const cf v = here ? mul(mulc(y[m], h1[m]), back) : (cf){0, 0};
            soft[n++] = v.re;
            soft[n++] = v.im;
            sum += fabsf(v.re) + fabsf(v.im);
        }
    }
    const float scale = 2 * DR_SOFT / sum; /* the decoder wants a couple of units each */
    for (int i = 0; i < DR_SOFT; i++) {
        soft[i] *= scale;
    }
    return true;
}
