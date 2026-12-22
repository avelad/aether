/* Shared signal processing of the 4G and 5G decoders (cl_dsp.h). */
#include <math.h>
#include <string.h>

#include "cl_dsp.h"

/* ---- FFT, radix 4 with one radix-2 stage where needed, in place: 1024, 2048, 4096 and 16384 points ---- */
typedef struct {
    int n;
    cf *tw;
    uint16_t *rev;
} plan_t;
static const plan_t *fft_plan(int n)
{
    static plan_t plans[4];
    static cf tw[(1024 + 2048 + 4096 + 16384) / 4 * 3];
    static uint16_t rev[1024 + 2048 + 4096 + 16384];
    static int used;
    plan_t *p = plans;
    while (p->n && p->n != n) {
        p++;
    }
    if (p->n) {
        return p;
    }
    int lg = 0;
    while (1 << lg < n) {
        lg++;
    }
    p->n = n;
    p->tw = tw + used / 4 * 3;
    p->rev = rev + used;
    used += n;
    for (int i = 0; i < n / 4 * 3; i++) {
        p->tw[i] = rot(-CL_2PI * i / n);
    }
    for (int i = 0; i < n; i++) {
        int r = 0;
        for (int b = 0; b < lg; b++) {
            r |= ((i >> b) & 1) << (lg - 1 - b);
        }
        p->rev[i] = (uint16_t)r;
    }
    return p;
}
const uint16_t *cl_fft_order(int n)
{
    return fft_plan(n)->rev;
}
void cl_fft(cf *x, int n)
{
    const uint16_t *rev = cl_fft_order(n);
    for (int i = 0; i < n; i++) {
        const int j = rev[i];
        if (j > i) {
            cf t = x[i];
            x[i] = x[j];
            x[j] = t;
        }
    }
    cl_fft_ordered(x, n);
}
void cl_fft_ordered(cf *x, int n)
{
    const cf *s_tw = fft_plan(n)->tw;
    for (int i = 0; i < n; i += 4) { /* the first two stages have no multiplications */
        cf a = x[i];
        cf b = x[i + 1];
        cf c = x[i + 2];
        cf d = x[i + 3];
        cf p = {a.re + b.re, a.im + b.im};
        cf q = {a.re - b.re, a.im - b.im};
        cf r = {c.re + d.re, c.im + d.im};
        cf s = {c.im - d.im, d.re - c.re};
        x[i] = (cf){p.re + r.re, p.im + r.im};
        x[i + 2] = (cf){p.re - r.re, p.im - r.im};
        x[i + 1] = (cf){q.re + s.re, q.im + s.im};
        x[i + 3] = (cf){q.re - s.re, q.im - s.im};
    }
    int h = 4;
    for (; 2 * h < n; h *= 4) {
        const int st = n / (4 * h);
        for (int i = 0; i < n; i += 4 * h) {
            cf *restrict a = x + i;
            cf *restrict b = a + h;
            cf *restrict c = b + h;
            cf *restrict d = c + h;
            const cf *w1 = s_tw;
            const cf *w2 = s_tw;
            const cf *w3 = s_tw;
            for (int k = 0; k < h; k++, w1 += st, w2 += 2 * st, w3 += 3 * st) {
                const cf t = mul(b[k], *w2);
                const cf u = mul(c[k], *w1);
                const cf v = mul(d[k], *w3);
                const cf p = {a[k].re + t.re, a[k].im + t.im};
                const cf q = {a[k].re - t.re, a[k].im - t.im};
                const cf r = {u.re + v.re, u.im + v.im};
                const cf z = {u.im - v.im, v.re - u.re};
                a[k] = (cf){p.re + r.re, p.im + r.im};
                c[k] = (cf){p.re - r.re, p.im - r.im};
                b[k] = (cf){q.re + z.re, q.im + z.im};
                d[k] = (cf){q.re - z.re, q.im - z.im};
            }
        }
    }
    if (h < n) {
        for (int k = 0; k < h; k++) {
            const cf t = mul(x[k + h], s_tw[k]);
            const cf u = x[k];
            x[k] = (cf){u.re + t.re, u.im + t.im};
            x[k + h] = (cf){u.re - t.re, u.im - t.im};
        }
    }
}
/* ---- Bluestein: 15 kHz bins k0..k0+m-1 out of a symbol whose length is not a power of two ---- */
static struct {
    int msps, k0, m, len, nf;
    cf pre[2700], post[1300], h[4096], b[4096];
} bz;
void cl_ofdm_init(int msps, int k0, int m)
{
    if (bz.msps == msps && bz.k0 == k0 && bz.m == m) {
        return;
    }
    const double a = 15e3 / (msps * 1e6);
    bz.msps = msps;
    bz.k0 = k0;
    bz.m = m;
    bz.len = (int)(msps * 1e6 / 15e3 + 0.5);
    bz.nf = bz.len + m <= 2048 ? 2048 : 4096;
    for (int n = 0; n < bz.len; n++) {
        bz.pre[n] = rot(-CL_2PI * fmod(a * ((double)n * n / 2 + (double)k0 * n), 1));
    }
    for (int k = 0; k < m; k++) {
        bz.post[k] = rot(-CL_2PI * fmod(a * (double)k * k / 2, 1));
    }
    memset(bz.h, 0, bz.nf * sizeof(cf));
    for (int i = 0; i < m; i++) {
        bz.h[i] = rot(CL_2PI * fmod(a * (double)i * i / 2, 1));
    }
    for (int i = 1; i < bz.len; i++) {
        bz.h[bz.nf - i] = rot(CL_2PI * fmod(a * (double)i * i / 2, 1));
    }
    cl_fft(bz.h, bz.nf);
    for (int i = 0; i < bz.nf; i++) {
        bz.h[i].re /= bz.nf;
        bz.h[i].im /= bz.nf;
    }
}
bool cl_ofdm_symbol(
    const int16_t *iq, int n, float mr, float mi, double start, double early, double cfo, cf *out)
{
    const double fs = bz.msps * 1e6;
    int s = (int)floor(start - early + 0.5);
    if (s < 0 && s > -3 * bz.msps) {
        s = 0;
    }
    if (s < 0 || s + bz.len > n) {
        return false;
    }
    const cf st = rot(-CL_2PI * cfo / fs);
    cf p = rot(-CL_2PI * fmod(cfo * s / fs, 1));
    iq += 2 * s;
    for (int i = 0; i < bz.len; i++) {
        const cf v = {iq[2 * i] - mr, iq[2 * i + 1] - mi};
        bz.b[i] = mul(mul(v, p), bz.pre[i]);
        p = mul(p, st);
        if ((i & 255) == 255) {
            const float g = 1.5f - 0.5f * mag2(p);
            p.re *= g;
            p.im *= g;
        }
    }
    memset(bz.b + bz.len, 0, (bz.nf - bz.len) * sizeof(cf));
    cl_fft(bz.b, bz.nf);
    for (int i = 0; i < bz.nf; i++) {
        const cf v = mul(bz.b[i], bz.h[i]);
        bz.b[i] = (cf){v.re, -v.im};
    } /* conj: the inverse through the same FFT */
    cl_fft(bz.b, bz.nf);
    const double d = (s - start) / fs * 15e3;
    const cf rs = rot(-CL_2PI * d);
    cf r = rot(-CL_2PI * fmod(d * bz.k0, 1));
    for (int k = 0; k < bz.m; k++) {
        const cf v = {bz.b[k].re, -bz.b[k].im};
        out[k] = mul(mul(v, bz.post[k]), r);
        r = mul(r, rs);
    }
    return true;
}
void cl_mean(const int16_t *iq, int n, float *r, float *i)
{
    int32_t a = 0;
    int32_t b = 0;
    for (int k = 0; k < n; k++) {
        a += iq[2 * k];
        b += iq[2 * k + 1];
    }
    *r = (float)a / n;
    *i = (float)b / n;
}
/* ---- Gold sequence (CL_TS 36.211 7.2, CL_TS 38.211 5.2.1), CRC, bits ---- */
gold_t cl_gold(uint32_t c)
{
    gold_t g = {1, c};
    for (int i = 0; i < 1600; i++) {
        gold_bit(&g);
    }
    return g;
}
void cl_descramble(float *e, int n, uint32_t c)
{
    gold_t g = cl_gold(c);
    for (int i = 0; i < n; i++) {
        if (gold_bit(&g)) {
            e[i] = -e[i];
        }
    }
}
uint32_t cl_crc(const uint8_t *b, int n, uint32_t poly, int w, uint32_t r)
{
    for (int i = 0; i < n; i++) {
        const int t = ((r >> (w - 1)) & 1) ^ b[i];
        r = (r << 1) & ((1u << w) - 1);
        if (t) {
            r ^= poly;
        }
    }
    return r;
}
uint32_t cl_bits(const uint8_t *b, int n)
{
    uint32_t v = 0;
    while (n--) {
        v = v << 1 | *b++;
    }
    return v;
}
/* ---- channel ---- */
float cl_channel(cf *h, const int16_t *k, int n, int span, int a, int b, cf *H)
{
    cf s = {0, 0};
    int st = 1 << 30;
    float nv = 0;
    for (int i = 1; i < n; i++) {
        if (k[i] - k[i - 1] < st) {
            st = k[i] - k[i - 1];
        }
    }
    for (int i = 1; i < n; i++) {
        if (k[i] - k[i - 1] == st) {
            const cf v = mulc(h[i], h[i - 1]);
            s.re += v.re;
            s.im += v.im;
        }
    }
    const double sl = atan2(s.im, s.re) / st;
    {
        cf q = rot(-sl * k[0]);
        const cf q1 = rot(-sl * st);
        for (int i = 0; i < n; i++) {
            if (i) {
                q = k[i] - k[i - 1] == st ? mul(q, q1) : mul(q, rot(-sl * (k[i] - k[i - 1])));
            }
            h[i] = mul(h[i], q);
        }
    }
    int lo = 0;
    int hi = 0;
    int cnt = 0;
    int j = 0;
    cf sum = {0, 0};
    cf p = rot(sl * a);
    const cf ps = rot(sl);
    for (int v = a; v < b; v++) {
        while (hi < n && k[hi] <= v + span) {
            sum.re += h[hi].re;
            sum.im += h[hi].im;
            hi++;
        }
        while (lo < hi && k[lo] < v - span) {
            sum.re -= h[lo].re;
            sum.im -= h[lo].im;
            lo++;
        }
        const float g = hi > lo ? 1.f / (hi - lo) : 0;
        const cf m = {sum.re * g, sum.im * g};
        H[v - a] = mul(m, p);
        p = mul(p, ps);
        while (j < n && k[j] <= v) {
            nv += (h[j].re - m.re) * (h[j].re - m.re) + (h[j].im - m.im) * (h[j].im - m.im);
            cnt += hi - lo;
            j++;
        }
    }
    const float q = (float)cnt / n;
    return nv / n * q / (q - 1 > .5f ? q - 1 : .5f);
}
cf cl_grid[14 * CL_ROW];
double cl_symbol_at(int l)
{
    return (160 + 2192 * l + (l >= 7 ? 16 : 0)) * CL_TS;
}
