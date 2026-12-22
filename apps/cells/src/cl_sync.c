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

static cf s_spec[CL_BURST];

/* What one of the two that search works in. */
typedef struct {
    cf work[4096], line[4096];
    float sum[4097];
    cl_hit_t hits[CL_HITS_MAX];
    int count;
} lane_t;
static lane_t s_lane[2];
/* Set by who has a second task to run it on. */
void (*cl_sync_both)(void (*fn)(int lane));

/* ---- sequences ---- */

/* 62 (4G, TS 36.211 6.11.1) or 127 (5G, TS 38.211 7.4.2.2) subcarriers. */
static int pss_len(bool nr)
{
    return nr ? 127 : 62;
}
static int pss_bin(bool nr, int n)
{
    if (nr) {
        return n - 64;
    }
    return n < 31 ? n - 31 : n - 30;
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
    static uint8_t x0[127];
    static uint8_t x1[127];
    if (!x0[0]) {
        mseq(x0, 4, 1);
        mseq(x1, 1, 1);
    }
    const int m0 = 15 * (n1 / 112) + 5 * n2;
    const int m1 = n1 % 112;
    for (int n = 0; n < 127; n++) {
        d[n] = x0[(n + m0) % 127] ^ x1[(n + m1) % 127] ? -1 : 1;
    }
}
/* TS 36.211 6.11.2.1, for the first (half 0) or second half of the frame. */
static void sss_lte(int n1, int n2, int half, int8_t *d)
{
    static uint8_t s[31];
    static uint8_t c[31];
    static uint8_t z[31];
    if (!s[4]) {
        s[4] = c[4] = z[4] = 1;
        for (int i = 0; i < 26; i++) {
            s[i + 5] = s[i + 2] ^ s[i];
            c[i + 5] = c[i + 3] ^ c[i];
            z[i + 5] = z[i + 4] ^ z[i + 2] ^ z[i + 1] ^ z[i];
        }
    }
    const int qp1 = n1 / 30;
    const int q = (n1 + qp1 * (qp1 + 1) / 2) / 30;
    const int mp = n1 + q * (q + 1) / 2;
    const int m0 = mp % 31;
    const int m1 = (m0 + mp / 31 + 1) % 31;
    const int a = half ? m1 : m0;
    const int b = half ? m0 : m1;
    for (int n = 0; n < 31; n++) {
        d[2 * n] = s[(n + a) % 31] ^ c[(n + n2) % 31] ? -1 : 1;
        d[2 * n + 1] = s[(n + b) % 31] ^ c[(n + n2 + 3) % 31] ^ z[(n + a % 8) % 31] ? -1 : 1;
    }
}

/* ---- one signal at the full rate ---- */

/* The `pss_len` subcarriers of one symbol, `off` Hz from the tuned centre. */
#define SPAN 64 /* subcarriers either side: what 5G's signals take */
static bool subcarriers(const int16_t *iq, int msps, double start, double off, bool nr, cf *out)
{
    static cf all[2 * SPAN + 1];
    const int len = (int)(msps * 1e6 / 15e3 + 0.5);
    const int s0 = (int)floor(start + 0.5);
    const int m = pss_len(nr);
    if (s0 < 0 || s0 + len > CL_BURST) {
        return false;
    }
    float mr;
    float mi;
    cl_mean(iq, CL_BURST, &mr, &mi);
    cl_ofdm_init(msps, -SPAN, 2 * SPAN + 1);
    if (!cl_ofdm_symbol(iq, CL_BURST, mr, mi, start, 0, off, all)) {
        return false;
    }
    for (int n = 0; n < m; n++) {
        out[n] = all[SPAN + pss_bin(nr, n)];
    }
    return true;
}

/* A primary signal in time, `len` samples of its useful part at `rate`. */
static void pss_wave(bool nr, int n2, int len, double rate, double off, cf *out)
{
    static cf d[127];
    const int m = pss_len(nr);
    pss_seq(nr, n2, d);
    /* One subcarrier's step turns as the sample goes on, and so does the first. */
    const cf s1 = rot(CL_2PI * 15e3 / rate);
    const cf f1 = rot(CL_2PI * (15e3 * pss_bin(nr, 0) + off) / rate);
    cf st = {1, 0};
    cf first = {1, 0};
    for (int i = 0; i < len; i++) {
        if (!(i & 63)) { /* before the products drift */
            st = rot(CL_2PI * 15e3 * i / rate);
            first = rot(CL_2PI * (15e3 * pss_bin(nr, 0) + off) * i / rate);
        }
        cf a = {0, 0};
        cf p = first;
        for (int k = 0; k < m; k++) {
            if (!nr && k == 31) {
                p = mul(p, st); /* 4G leaves the centre one empty */
            }
            const cf x = mul(d[k], p);
            a.re += x.re;
            a.im += x.im;
            p = mul(p, st);
        }
        out[i] = a;
        st = mul(st, s1);
        first = mul(first, f1);
    }
}

/* What frequency offset is left, Hz: the primary signal's second half against its first. */
static float drift(const int16_t *iq, int msps, double start, double off, bool nr, int n2)
{
    static struct {
        bool made;
        cf w[2700];
    } waves[2][2][3];
    const int len = (int)(msps * 1e6 / 15e3 + 0.5);
    const int s0 = (int)floor(start + 0.5);
    typeof(&waves[0][0][0]) t = &waves[msps == 40][nr][n2];
    if (!t->made) {
        t->made = true;
        pss_wave(nr, n2, len, msps * 1e6, 0, t->w);
    }
    float mr;
    float mi;
    cl_mean(iq, CL_BURST, &mr, &mi);
    const cf step = rot(-CL_2PI * off / (msps * 1e6));
    cf half[2] = {{0, 0}, {0, 0}};
    cf p = {1, 0};
    for (int i = 0; i < len; i++) {
        const cf x = mul((cf){iq[2 * (s0 + i)] - mr, iq[2 * (s0 + i) + 1] - mi}, p);
        const cf y = mulc(x, t->w[i]);
        half[i >= len / 2].re += y.re;
        half[i >= len / 2].im += y.im;
        p = mul(p, step);
        if ((i & 127) == 127) {
            const float g = 1.5f - 0.5f * mag2(p);
            p.re *= g;
            p.im *= g;
        }
    }
    const cf z = mulc(half[1], half[0]);
    return atan2f(z.im, z.re) / (float)CL_2PI * 30e3f;
}

/* The cell whose secondary signal q (equalised, e its energy) is most like. */
static void sss_best(const cf *q, float e, cl_hit_t *h, int n2, int only)
{
    const int m = pss_len(h->nr);
    const int groups = h->nr ? 336 : 168;
    const int from = only >= 0 ? only / 3 : 0;
    const int to = only >= 0 ? from + 1 : groups;
    int8_t sg[127];
    float best = 0;
    for (int n1 = from; n1 < to; n1++) {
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
}

/* The secondary signal, with the primary as its channel. h->pos is moved
 * onto the start the primary's phase slope gives. */
static bool secondary(const int16_t *iq, int msps, double off, cl_hit_t *h, int n2, int only)
{
    static cf p[127];
    static cf q[127];
    static cf d[127];
    static cf c[127];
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
    h->cfo += drift(iq, msps, h->pos, off, h->nr, n2);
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
    sss_best(q, e, h, n2, only);
    return true;
}

/* ---- the search ---- */

/* The primary signal's spectrum on `n` bins of `bin` Hz, conjugated, for a
 * carrier `frac` Hz above the middle one. It is in the transform's own order,
 * as every line is: no correlation has to put anything in place. */
static void template_make(bool nr, int n2, int n, double bin, float frac, cf *out)
{
    const int len = (int)(n * bin / 15e3 + 0.5);
    memset(out, 0, (size_t)n * sizeof *out);
    pss_wave(nr, n2, len, n * bin, frac, out);
    float e = 0;
    for (int i = 0; i < len; i++) {
        e += mag2(out[i]);
    }
    cl_fft(out, n);
    const float g = 1 / sqrtf(e);
    const uint16_t *order = cl_fft_order(n);
    for (int i = 0; i < n; i++) {
        const int j = order[i];
        if (j < i) {
            continue;
        }
        const cf a = out[i];
        const cf b = out[j];
        out[i] = (cf){b.re * g, -b.im * g};
        out[j] = (cf){a.re * g, -a.im * g};
    }
}

/* Carriers fall between bins: templates are kept for a few offsets. */
#define LTE_BINS  1024
#define NR_BINS   2048
#define LTE_KINDS 5
#define NR_KINDS  3
static cf s_lte[LTE_KINDS][3][LTE_BINS], s_nr[NR_KINDS][3][NR_BINS];
static void banks_make(void)
{
    static bool made;
    if (made) {
        return;
    }
    made = true;
    for (int i = 0; i < LTE_KINDS + NR_KINDS; i++) {
        const bool nr = i >= LTE_KINDS;
        const int k = nr ? i - LTE_KINDS : i;
        const int kinds = nr ? NR_KINDS : LTE_KINDS;
        for (int n2 = 0; n2 < 3; n2++) {
            template_make(nr, n2, nr ? NR_BINS : LTE_BINS, BIN, ((k + 0.5f) / kinds - 0.5f) * (float)BIN,
                nr ? s_nr[k][n2] : s_lte[k][n2]);
        }
    }
}
static int kind(float frac, int kinds)
{
    const int i = (int)floorf((frac / (float)BIN + 0.5f) * (float)kinds);
    if (i < 0) {
        return 0;
    }
    return i >= kinds ? kinds - 1 : i;
}

/* The line's energy up to each of its samples. */
static void energy(lane_t *w, int n)
{
    /* The inverse through the same transform: conjugate in, conjugate out. */
    for (int i = 0; i < n; i++) {
        w->work[i] = (cf){w->line[i].re, -w->line[i].im};
    }
    cl_fft_ordered(w->work, n);
    w->sum[0] = 0;
    for (int i = 0; i < n; i++) {
        w->sum[i + 1] = w->sum[i] + mag2(w->work[i]);
    }
}
/* How much of the line's energy at its best place is the template's. `tight`:
 * the line has no more samples than the signal is wide. */
static float peak(lane_t *w, int n, int len, const cf *t, bool tight, float *at)
{
    for (int i = 0; i < n; i++) {
        const cf v = mul(w->line[i], t[i]);
        w->work[i] = (cf){v.re, -v.im};
    }
    cl_fft_ordered(w->work, n);
    float best = 0;
    int where = 0; /* half samples */
    for (int i = 0; i + len < n; i++) {
        const cf a = w->work[i];
        const cf b = w->work[i + 1];
        const float e = w->sum[i + len] - w->sum[i];
        const float v = mag2(a);
        if (v > best * e) {
            best = v / (e + 1e-9f);
            where = 2 * i;
        }
        /* Between two samples the peak shows in both, 2 / pi of it in each.
         * Without this a neighbouring raster's own peak can pass it. */
        const float h = tight ? mag2((cf){a.re + b.re, a.im + b.im}) * 0.6169f : 0;
        if (h > best * e) {
            best = h / (e + 1e-9f);
            where = 2 * i + 1;
        }
    }
    *at = (float)where / 2;
    return best;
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

static void carrier(lane_t *w, double fc, double hz, double shift, bool nr)
{
    const double d = hz - fc + shift;
    const int mid = (int)floor(d / BIN + 0.5);
    const int n = nr ? NR_BINS : LTE_BINS;
    const int k = kind((float)(d - mid * BIN), nr ? NR_KINDS : LTE_KINDS);
    const uint16_t *order = cl_fft_order(n);
    for (int i = 0; i < n; i++) {
        const int b = order[i];
        w->line[i] = s_spec[(mid + (b < n / 2 ? b : b - n)) & (CL_BURST - 1)];
    }
    energy(w, n);
    for (int n2 = 0; n2 < 3; n2++) {
        float at;
        const float best =
            peak(w, n, (int)(n * BIN / 15e3 + 0.5), nr ? s_nr[k][n2] : s_lte[k][n2], true, &at);
        if (best >= PSS_MIN) {
            const cl_hit_t h = {.nr = nr,
                .hz = hz,
                .pci = -1 - n2,
                .pss = best,
                .pos = (double)at * CL_BURST / n,
                .cfo = (float)shift};
            hit_add(w->hits, &w->count, &h);
        }
    }
}

static void spectrum(const int16_t *iq)
{
    float mr;
    float mi;
    cl_mean(iq, CL_BURST, &mr, &mi);
    for (int i = 0; i < CL_BURST; i++) {
        s_spec[i] = (cf){iq[2 * i] - mr, iq[2 * i + 1] - mi};
    }
    cl_fft(s_spec, CL_BURST);
}

/* The carriers of a search: each lane takes the next one nobody has. */
static struct {
    double hz, shift;
    bool nr;
} s_jobs[9 * 160];
static int s_job_count, s_job_next;
static double s_job_fc;
static void lane(int which)
{
    lane_t *w = &s_lane[which];
    w->count = 0;
    for (int i; (i = __atomic_fetch_add(&s_job_next, 1, __ATOMIC_RELAXED)) < s_job_count;) {
        carrier(w, s_job_fc, s_jobs[i].hz, s_jobs[i].shift, s_jobs[i].nr);
    }
}
static void job(double hz, double shift, bool nr)
{
    if (s_job_count < (int)(sizeof s_jobs / sizeof *s_jobs)) {
        s_jobs[s_job_count++] = (typeof(s_jobs[0])){hz, shift, nr};
    }
}

int cl_sync_search(const int16_t *iq, double fc, float ppm, unsigned what, cl_hit_t *hits)
{
    static cl_hit_t raw[CL_HITS_MAX];
    int count = 0;
    spectrum(iq);
    banks_make();
    s_job_count = s_job_next = 0;
    s_job_fc = fc;
    for (int w = what & CL_WIDE ? -4 : 0; w <= (what & CL_WIDE ? 4 : 0); w++) {
        const double shift = ppm * 1e-6 * fc + w * 5e3;
        /* 4G: every 100 kHz. */
        const int lo = (int)ceil((fc - 5.05e6) / 1e5);
        const int hi = (int)floor((fc + 5.05e6) / 1e5);
        /* One in five has the same template (512 bins on), and stays in the cache with it. */
        for (int k = 0; what & CL_4G && k < 5; k++) {
            for (int r = lo + k; r <= hi; r += 5) {
                job(r * 1e5, shift, false);
            }
        }
        /* 5G: N x 1.2 MHz + M x 50 kHz (TS 38.104 5.4.3.1). */
        for (int n = (int)((fc - 6.3e6) / 1.2e6); what & CL_5G && n <= (int)((fc + 6.3e6) / 1.2e6) + 1; n++) {
            for (int m = 1; m <= 5; m += 2) {
                const double hz = n * 1.2e6 + m * 5e4;
                if (fabs(hz - fc) <= 5.05e6) {
                    job(hz, shift, true);
                }
            }
        }
    }
    s_lane[1].count = 0;
    if (cl_sync_both) {
        cl_sync_both(lane);
    } else {
        lane(0);
    }
    for (int l = 0; l < 2; l++) {
        for (int i = 0; i < s_lane[l].count; i++) {
            hit_add(raw, &count, &s_lane[l].hits[i]);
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
    /* On the signal and the empty subcarriers beside it, no more: the rest is energy that is not its own. */
    static struct {
        int nr, n2, n, msps, kind;
        cf t[4096];
    } was = {.n = 0};
    const double bin = msps * 1e6 / CL_BURST;
    const int whole = nr ? 4096 : 2048;
    const int n = msps == 40 ? 1024 : whole;
    const int side = (int)((nr ? 1e6 : 0.55e6) / bin);
    const int mid = (int)floor(off_hz / bin + 0.5);
    const int k = (int)floor((off_hz / bin - mid) * 8 + 0.5);
    if (was.nr != nr || was.n2 != pci % 3 || was.n != n || was.msps != msps || was.kind != k) {
        was.nr = nr;
        was.n2 = pci % 3;
        was.n = n;
        was.msps = msps;
        was.kind = k;
        template_make(nr, pci % 3, n, bin, (float)(k * bin / 8), was.t);
    }
    lane_t *w = &s_lane[0];
    spectrum(iq);
    const uint16_t *order = cl_fft_order(n);
    for (int i = 0; i < n; i++) {
        const int b = order[i] < n / 2 ? order[i] : order[i] - n;
        w->line[i] = b < -side || b > side ? (cf){0, 0} : s_spec[(mid + b) & (CL_BURST - 1)];
    }
    energy(w, n);
    float at;
    const float best = peak(w, n, (int)(n * bin / 15e3 + 0.5), was.t, false, &at);
    *hit = (cl_hit_t){.nr = nr, .pci = pci, .pss = best, .pos = (double)at * CL_BURST / n};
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
