/*
 * Cell search (cl_sync.h).
 *
 * A burst's spectrum is taken once. A carrier on the 100 kHz raster is then a
 * run of its bins: moved to zero and transformed back, it is that carrier
 * alone at about 1 MS/s, and multiplied first by a primary signal's
 * conjugate spectrum it is the correlation at every delay at once. So one
 * 16384-point transform and a few hundred of 1024 search 10 MHz.
 */
#include <math.h>
#include <string.h>

#include "cl_dsp.h"
#include "cl_sync.h"

#define FS       16e6
#define BIN      (FS / CL_BURST)
#define SYMBOL   (FS / 15e3)
#define SLOT_GAP (2192 * CL_TS) /* one symbol to the next, seconds */

/* Measured over 770 recorded bursts of ten real cells. Noise passes PSS_MIN
 * once in two bursts, and eight times as often at 0.20, where checking it
 * takes longer than the search. Past CL_SSS_SURE nothing false shows; between
 * SSS_MIN and that a hit may be noise, and the caller asks for another look. */
#define PSS_MIN 0.24f
#define SSS_MIN 0.16f

static cf s_spec[CL_BURST], s_work[2048], s_line[2048];
static float s_sum[2049];

/* ---- sequences ---- */

/* 62 (4G, TS 36.211 6.11.1) or 127 (5G, TS 38.211 7.4.2.2) subcarriers. */
static int pss_len(bool nr)
{
    return nr ? 127 : 62;
}
static int pss_bin(bool nr, int n)
{
    return nr ? n - 64 : n < 31 ? n - 31 : n - 30;
}
/* x(i+7) = x(i+tap) + x(i) */
static void mseq(uint8_t *x, int tap, uint32_t init)
{
    for (int i = 0; i < 7; i++) {
        x[i] = init >> i & 1;
    }
    for (int i = 0; i < 120; i++) {
        x[i + 7] = x[i + tap] ^ x[i];
    }
}
static void pss_seq(bool nr, int n2, cf *d)
{
    if (nr) {
        uint8_t x[127];
        mseq(x, 4, 0x76); /* x(6..0) = 1110110 */
        for (int n = 0; n < 127; n++) {
            d[n] = (cf){x[(n + 43 * n2) % 127] ? -1 : 1, 0};
        }
        return;
    }
    static const uint8_t root[3] = {25, 29, 34};
    for (int n = 0; n < 62; n++) {
        const int q = n < 31 ? n * (n + 1) : (n + 1) * (n + 2);
        d[n] = rot(-CL_2PI * (root[n2] * q % 126) / 126.0);
    }
}
static void sss_nr(int n1, int n2, int8_t *d)
{
    static uint8_t x0[127], x1[127];
    if (!x0[0]) {
        mseq(x0, 4, 1);
        mseq(x1, 1, 1);
    }
    const int m0 = 15 * (n1 / 112) + 5 * n2, m1 = n1 % 112;
    for (int n = 0; n < 127; n++) {
        d[n] = x0[(n + m0) % 127] ^ x1[(n + m1) % 127] ? -1 : 1;
    }
}
/* TS 36.211 6.11.2.1, for the first (half 0) or second half of the frame. */
static void sss_lte(int n1, int n2, int half, int8_t *d)
{
    static uint8_t s[31], c[31], z[31];
    if (!s[4]) {
        s[4] = c[4] = z[4] = 1;
        for (int i = 0; i < 26; i++) {
            s[i + 5] = s[i + 2] ^ s[i];
            c[i + 5] = c[i + 3] ^ c[i];
            z[i + 5] = z[i + 4] ^ z[i + 2] ^ z[i + 1] ^ z[i];
        }
    }
    const int qp1 = n1 / 30, q = (n1 + qp1 * (qp1 + 1) / 2) / 30, mp = n1 + q * (q + 1) / 2;
    const int m0 = mp % 31, m1 = (m0 + mp / 31 + 1) % 31, a = half ? m1 : m0, b = half ? m0 : m1;
    for (int n = 0; n < 31; n++) {
        d[2 * n] = s[(n + a) % 31] ^ c[(n + n2) % 31] ? -1 : 1;
        d[2 * n + 1] = s[(n + b) % 31] ^ c[(n + n2 + 3) % 31] ^ z[(n + a % 8) % 31] ? -1 : 1;
    }
}

/* ---- one signal at the full rate ---- */

static cf s_base[2700]; /* the last symbol subcarriers() took, its carrier at zero */

/* `len` subcarriers of one symbol by the plain sum, `off` Hz from the tuned centre. */
static bool subcarriers(const int16_t *iq, int msps, double start, double off, bool nr, cf *out)
{
    const int len = (int)(msps * 1e6 / 15e3 + 0.5), s0 = (int)floor(start + 0.5), m = pss_len(nr);
    if (s0 < 0 || s0 + len > CL_BURST) {
        return false;
    }
    float mr, mi;
    cl_mean(iq, CL_BURST, &mr, &mi);
    const cf step = rot(-CL_2PI * off / (msps * 1e6)), turn = rot(-CL_2PI * 15e3 / (msps * 1e6));
    cf p = {1, 0};
    for (int i = 0; i < len; i++) {
        s_base[i] = mul((cf){iq[2 * (s0 + i)] - mr, iq[2 * (s0 + i) + 1] - mi}, p);
        p = mul(p, step);
        if ((i & 127) == 127) {
            const float g = 1.5f - 0.5f * mag2(p);
            p.re *= g;
            p.im *= g;
        }
    }
    /* Horner's rule at exp(-2 pi i k / len): one multiplication a sample. */
    cf w = rot(-CL_2PI * 15e3 * pss_bin(nr, 0) / (msps * 1e6));
    for (int n = 0; n < m; n++) {
        if (n) {
            w = mul(w, turn);
            if (!nr && n == 31) {
                w = mul(w, turn); /* 4G leaves the centre one empty */
            }
        }
        cf a = {0, 0};
        for (int i = len - 1; i >= 0; i--) {
            a = mul(a, w);
            a.re += s_base[i].re;
            a.im += s_base[i].im;
        }
        const double d = CL_2PI * 15e3 * pss_bin(nr, n) * (start - s0) / (msps * 1e6);
        out[n] = mul(a, rot(d));
    }
    return true;
}

/* What frequency offset is left, Hz: the primary signal's second half against its first. */
static float drift(const cf *d, bool nr, int msps)
{
    const int len = (int)(msps * 1e6 / 15e3 + 0.5), m = pss_len(nr);
    cf half[2] = {{0, 0}, {0, 0}};
    for (int i = 0; i < len; i++) {
        cf a = {0, 0}, p = rot(CL_2PI * 15e3 * pss_bin(nr, 0) * i / (msps * 1e6));
        const cf st = rot(CL_2PI * 15e3 * i / (msps * 1e6));
        for (int k = 0; k < m; k++) {
            if (!nr && k == 31) {
                p = mul(p, st);
            }
            const cf x = mul(d[k], p);
            a.re += x.re;
            a.im += x.im;
            p = mul(p, st);
        }
        const cf y = mulc(s_base[i], a);
        half[i >= len / 2].re += y.re;
        half[i >= len / 2].im += y.im;
    }
    const cf z = mulc(half[1], half[0]);
    return atan2f(z.im, z.re) / (float)CL_2PI * 30e3f;
}

/* The secondary signal, with the primary as its channel. h->pos is moved
 * onto the start the primary's phase slope gives. */
static bool secondary(const int16_t *iq, int msps, double off, cl_hit_t *h, int n2, int only)
{
    static cf p[127], q[127], d[127], c[127];
    const int m = pss_len(h->nr);
    const double fs = msps * 1e6;
    pss_seq(h->nr, n2, d);
    for (int pass = 0; pass < 2; pass++) {
        if (!subcarriers(iq, msps, h->pos, off, h->nr, p)) {
            return false;
        }
        cf s = {0, 0};
        for (int n = 0; n < m; n++) {
            p[n] = mulc(p[n], d[n]);
            if (n && (h->nr || n != 31)) {
                const cf x = mulc(p[n], p[n - 1]);
                s.re += x.re;
                s.im += x.im;
            }
        }
        if (!pass) {
            /* Early by t: subcarriers turn by -2 pi 15 kHz t from one to the next. */
            h->pos -= atan2(s.im, s.re) / (CL_2PI * 15e3) * fs;
        }
    }
    h->cfo += drift(d, h->nr, msps);
    float e = 0;
    for (int n = 0; n < m; n++) {
        cf a = {0, 0};
        int k = 0;
        for (int i = n - 3; i <= n + 3; i++) {
            if (i >= 0 && i < m) {
                a.re += p[i].re;
                a.im += p[i].im;
                k++;
            }
        }
        c[n] = (cf){a.re / k, a.im / k};
        e += mag2(p[n]);
    }
    h->level = 10 * log10f(e / m / SYMBOL + 1e-9f);
    /* 5G sends it two symbols later, 4G (FDD) one before. */
    if (!subcarriers(iq, msps, h->pos + (h->nr ? 2 : -1) * SLOT_GAP * fs, off, h->nr, q)) {
        return false;
    }
    e = 0;
    for (int n = 0; n < m; n++) {
        q[n] = mulc(q[n], c[n]);
        e += mag2(q[n]);
    }
    int8_t sg[127];
    float best = 0;
    const int groups = h->nr ? 336 : 168;
    for (int n1 = only >= 0 ? only / 3 : 0; n1 < (only >= 0 ? only / 3 + 1 : groups); n1++) {
        for (int half = 0; half < (h->nr ? 1 : 2); half++) {
            if (h->nr) {
                sss_nr(n1, n2, sg);
            } else {
                sss_lte(n1, n2, half, sg);
            }
            cf a = {0, 0};
            for (int n = 0; n < m; n++) {
                a.re += sg[n] > 0 ? q[n].re : -q[n].re;
                a.im += sg[n] > 0 ? q[n].im : -q[n].im;
            }
            const float v = mag2(a) / (e * m + 1e-9f);
            if (v > best) {
                best = v;
                h->pci = 3 * n1 + n2;
                h->half = half;
            }
        }
    }
    h->sss = best;
    return true;
}

/* ---- the search ---- */

/* The primary signal's spectrum on `n` bins of BIN, conjugated, for a
 * carrier `frac` Hz above the middle bin. */
static void template_make(bool nr, int n2, int n, float frac, cf *out)
{
    static cf d[127];
    pss_seq(nr, n2, d);
    const int len = (int)(n * BIN / 15e3 + 0.5), m = pss_len(nr);
    const double rate = n * BIN;
    memset(out, 0, (size_t)n * sizeof *out);
    float e = 0;
    for (int i = 0; i < len; i++) {
        cf a = {0, 0}, p = rot(CL_2PI * (15e3 * pss_bin(nr, 0) + frac) * i / rate);
        const cf st = rot(CL_2PI * 15e3 * i / rate);
        for (int k = 0; k < m; k++) {
            if (!nr && k == 31) {
                p = mul(p, st);
            }
            const cf x = mul(d[k], p);
            a.re += x.re;
            a.im += x.im;
            p = mul(p, st);
        }
        out[i] = a;
        e += mag2(a);
    }
    cl_fft(out, n);
    const float g = 1 / sqrtf(e);
    for (int i = 0; i < n; i++) {
        out[i] = (cf){out[i].re * g, -out[i].im * g};
    }
}

typedef struct {
    int n;           /* bins, and samples of the narrow signal */
    cf t[3][2048];   /* one a primary signal */
    float frac;      /* what they were made for */
    bool made;
} bank_t;

/* Carriers fall between bins: templates are kept for a few offsets. */
static const bank_t *bank(bool nr, float frac)
{
    static bank_t lte[5], fast[3];
    bank_t *b = nr ? fast : lte;
    const int kinds = nr ? 3 : 5;
    int i = (int)floorf((frac / (float)BIN + 0.5f) * (float)kinds);
    i = i < 0 ? 0 : i >= kinds ? kinds - 1 : i;
    b += i;
    if (!b->made) {
        b->made = true;
        b->n = nr ? 2048 : 1024;
        b->frac = ((i + 0.5f) / kinds - 0.5f) * (float)BIN;
        for (int n2 = 0; n2 < 3; n2++) {
            template_make(nr, n2, b->n, b->frac, b->t[n2]);
        }
    }
    return b;
}

static void hit_add(cl_hit_t *hits, int *count, const cl_hit_t *h)
{
    /* Neighbouring rasters, and the same carrier's own echo, show the same
     * signal: the strongest stays. */
    for (int i = 0; i < *count; i++) {
        cl_hit_t *o = &hits[i];
        if (o->nr == h->nr && fabs(o->hz - h->hz) < 7e5 && fabs(o->pos - h->pos) < 1200) {
            if (h->pss > o->pss) {
                *o = *h;
            }
            return;
        }
    }
    if (*count < CL_HITS_MAX) {
        hits[(*count)++] = *h;
        return;
    }
    int low = 0;
    for (int i = 1; i < *count; i++) {
        low = hits[i].pss < hits[low].pss ? i : low;
    }
    if (h->pss > hits[low].pss) {
        hits[low] = *h;
    }
}

static void carrier(double fc, double hz, double shift, bool nr, cl_hit_t *hits, int *count)
{
    const double d = hz - fc + shift;
    const int mid = (int)floor(d / BIN + 0.5);
    const bank_t *b = bank(nr, (float)(d - mid * BIN));
    const int n = b->n;
    for (int i = 0; i < n; i++) {
        const int k = i < n / 2 ? i : i - n;
        s_line[i] = s_spec[(mid + k) & (CL_BURST - 1)];
    }
    memcpy(s_work, s_line, (size_t)n * sizeof(cf));
    /* The inverse through the same transform: conjugate in, conjugate out. */
    for (int i = 0; i < n; i++) {
        s_work[i].im = -s_work[i].im;
    }
    cl_fft(s_work, n);
    s_sum[0] = 0;
    for (int i = 0; i < n; i++) {
        s_sum[i + 1] = s_sum[i] + mag2(s_work[i]);
    }
    const int len = (int)(n * BIN / 15e3 + 0.5);
    for (int n2 = 0; n2 < 3; n2++) {
        for (int i = 0; i < n; i++) {
            const cf v = mul(s_line[i], b->t[n2][i]);
            s_work[i] = (cf){v.re, -v.im};
        }
        cl_fft(s_work, n);
        float best = 0;
        double at = 0;
        for (int i = 0; i + len <= n; i++) {
            const float e = s_sum[i + len] - s_sum[i], v = mag2(s_work[i]);
            if (v > best * e) {
                best = v / (e + 1e-9f);
                at = i;
            }
            /* Between two samples the peak shows in both, 2 / pi of it in each.
             * Without this a neighbouring raster's own peak can pass it. */
            const cf two = {s_work[i].re + s_work[i + 1].re, s_work[i].im + s_work[i + 1].im};
            const float h = mag2(two) * 0.6169f;
            if (i + len < n && h > best * e) {
                best = h / (e + 1e-9f);
                at = i + 0.5;
            }
        }
        if (best >= PSS_MIN) {
            const cl_hit_t h = {.nr = nr,
                .hz = hz,
                .pci = -1 - n2,
                .pss = best,
                .pos = at * CL_BURST / n,
                .cfo = (float)shift};
            hit_add(hits, count, &h);
        }
    }
}

static void spectrum(const int16_t *iq)
{
    float mr, mi;
    cl_mean(iq, CL_BURST, &mr, &mi);
    for (int i = 0; i < CL_BURST; i++) {
        s_spec[i] = (cf){iq[2 * i] - mr, iq[2 * i + 1] - mi};
    }
    cl_fft(s_spec, CL_BURST);
}

int cl_sync_search(const int16_t *iq, double fc, float ppm, unsigned what, cl_hit_t *hits)
{
    static cl_hit_t raw[CL_HITS_MAX];
    int count = 0;
    spectrum(iq);
    for (int w = what & CL_WIDE ? -4 : 0; w <= (what & CL_WIDE ? 4 : 0); w++) {
        const double shift = ppm * 1e-6 * fc + w * 5e3;
        /* 4G: every 100 kHz. */
        for (int r = (int)ceil((fc - 5.05e6) / 1e5); what & CL_4G && r <= (int)floor((fc + 5.05e6) / 1e5);
            r++) {
            carrier(fc, r * 1e5, shift, false, raw, &count);
        }
        /* 5G: N x 1.2 MHz + M x 50 kHz (TS 38.104 5.4.3.1). */
        for (int n = (int)((fc - 6.3e6) / 1.2e6); what & CL_5G && n <= (int)((fc + 6.3e6) / 1.2e6) + 1; n++) {
            for (int m = 1; m <= 5; m += 2) {
                const double hz = n * 1.2e6 + m * 5e4;
                if (fabs(hz - fc) <= 5.05e6) {
                    carrier(fc, hz, shift, true, raw, &count);
                }
            }
        }
    }
    int kept = 0;
    for (int i = 0; i < count; i++) {
        cl_hit_t h = raw[i];
        if (!secondary(iq, 16, h.hz - fc + h.cfo, &h, -1 - h.pci, -1) || h.sss < SSS_MIN) {
            continue;
        }
        int j = kept++;
        while (j && hits[j - 1].pss < h.pss) {
            hits[j] = hits[j - 1];
            j--;
        }
        hits[j] = h;
    }
    return kept;
}

/* ---- a cell already known ---- */

float cl_sync_find(const int16_t *iq, int msps, double off_hz, bool nr, int pci, cl_hit_t *hit)
{
    /* Down to 2 MS/s (4G) or 4 (5G) through a Hann window, then the plain correlation. */
    static float xr[8192], xi[8192], tr[267], ti[267];
    static cf d[127];
    const int rate = nr ? 4 : 2, dec = msps / rate, len = 4 * dec, tl = nr ? 267 : 133, m = pss_len(nr);
    float w[80], mr, mi;
    cl_mean(iq, CL_BURST, &mr, &mi);
    for (int i = 0; i < len; i++) {
        w[i] = 0.5f - 0.5f * cosf((float)CL_2PI * ((float)i + 0.5f) / (float)len);
    }
    pss_seq(nr, pci % 3, d);
    float et = 0;
    for (int i = 0; i < tl; i++) {
        cf a = {0, 0};
        for (int k = 0; k < m; k++) {
            const cf x = mul(d[k], rot(CL_2PI * 15e3 * pss_bin(nr, k) * i / (rate * 1e6)));
            a.re += x.re;
            a.im += x.im;
        }
        tr[i] = a.re;
        ti[i] = a.im;
        et += mag2(a);
    }
    int n = 0;
    const cf turn = rot(-CL_2PI * off_hz * dec / (msps * 1e6)), in = rot(-CL_2PI * off_hz / (msps * 1e6));
    cf ph = {1, 0}, tap[80];
    cf q = {1, 0};
    for (int i = 0; i < len; i++) {
        tap[i] = (cf){q.re * w[i], q.im * w[i]};
        q = mul(q, in);
    }
    for (; n * dec + len <= CL_BURST; n++) {
        cf a = {0, 0};
        for (int i = 0; i < len; i++) {
            const cf v = mul((cf){iq[2 * (n * dec + i)] - mr, iq[2 * (n * dec + i) + 1] - mi}, tap[i]);
            a.re += v.re;
            a.im += v.im;
        }
        a = mul(a, ph);
        ph = mul(ph, turn);
        if ((n & 127) == 127) {
            const float g = 1.5f - 0.5f * mag2(ph);
            ph.re *= g;
            ph.im *= g;
        }
        xr[n] = a.re;
        xi[n] = a.im;
    }
    float best = 0;
    int at = 0;
    for (int p = 0; p + tl <= n; p++) {
        float r = 0, i = 0, e = 0;
        for (int k = 0; k < tl; k++) {
            const float a = xr[p + k], b = xi[p + k];
            r += a * tr[k] + b * ti[k];
            i += b * tr[k] - a * ti[k];
            e += a * a + b * b;
        }
        const float v = (r * r + i * i) / (e * et + 1e-9f);
        if (v > best) {
            best = v;
            at = p;
        }
    }
    *hit = (cl_hit_t){.nr = nr, .pci = pci, .pss = best, .pos = at * dec + len / 2.0 - 0.5};
    if (best < 0.06f) {
        return 0;
    }
    if (!secondary(iq, msps, off_hz, hit, pci % 3, pci)) {
        return 0;
    }
    return best * hit->sss;
}

void cl_sync_spectrum(const int16_t *iq, float *acc, int bins)
{
    if (iq) {
        spectrum(iq);
    }
    const int per = CL_BURST / bins;
    for (int i = 0; i < CL_BURST; i++) {
        acc[((i + CL_BURST / 2) & (CL_BURST - 1)) / per] += mag2(s_spec[i]) / CL_BURST;
    }
}
