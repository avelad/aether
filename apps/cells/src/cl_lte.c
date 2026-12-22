/* 4G (LTE FDD) broadcast channels: PBCH, PDCCH with SI-RNTI, PDSCH (cl_lte.h). */
#include <math.h>
#include <string.h>

#include "cl_code.h"
#include "cl_dsp.h"
#include "cl_lte.h"
#include "cl_tables.h"

static void crs_seq(int ns, int l, int pci, int nrb, cf *r)
{
    gold_t g = cl_gold(1024u * (7 * (ns + 1) + l + 1) * (2 * pci + 1) + 2 * pci + 1);
    for (int i = 0; i < 110 - nrb; i++) {
        qp(&g);
    }
    for (int i = 0; i < 2 * nrb; i++) {
        r[i] = qp(&g);
    }
}
static int crs_v(int p, int l)
{
    const int ls = l % 7;
    if (p < 2) {
        if (ls == 0) {
            return 3 * p;
        }
        return ls == 4 ? 3 - 3 * p : -1;
    }
    return ls != 1 ? -1 : (3 * (l / 7) + (p == 3 ? 3 : 0)) % 6;
}
static cf *lte_row(int l)
{
    return cl_grid + l * CL_ROW;
}
static cf H[4][1200];
static float s_nv;
static bool have[14];
const double cl_lte_part_at[4] = {-150 / 16e6, 285e-6, 571e-6, 490e-6};
static bool lte_dem(const cl_lte_t *c, const int16_t *iq, int n, float mr, float mi, double t0, int l)
{
    cf *o = lte_row(l);
    if (!cl_ofdm_symbol(iq, n, mr, mi, (t0 + cl_symbol_at(l)) * c->msps * 1e6, 1.2 * c->msps,
            c->off + c->ppm * 1e-6 * c->fc, o)) {
        return false;
    }
    memmove(o + 6 * c->nrb, o + 6 * c->nrb + 1, 6 * c->nrb * sizeof(cf));
    return true; /* without the carrier at the centre */
}
/* The reference signals as received, with their own sequence taken off: by
 * port, symbol and place. */
static cf s_crs[2][14][200];
static cf s_seq[200];

/* Fills s_crs for ports 0 and 1. Returns how each turns from the one below it;
 * w, what they would add up to if all turned alike. */
static cf crs_read(const cl_lte_t *c, int sf, int ls, int le, float *w)
{
    cf s = {0, 0};
    *w = 0;
    for (int p = 0; p < 2; p++) {
        for (int l = ls; l < le; l++) {
            if (!have[l] || crs_v(p, l) < 0) {
                continue;
            }
            cf *pv = s_crs[p][l];
            crs_seq(2 * sf + l / 7, l % 7, c->pci, c->nrb, s_seq);
            const int v = (crs_v(p, l) + c->pci % 6) % 6;
            for (int i = 0; i < 2 * c->nrb; i++) {
                pv[i] = mulc(lte_row(l)[6 * i + v], s_seq[i]);
                if (i) {
                    const cf x = mulc(pv[i], pv[i - 1]);
                    s.re += x.re;
                    s.im += x.im;
                    *w += sqrtf(mag2(x));
                }
            }
        }
    }
    return s;
}

/* How they turn in four symbols; a: how much from a subcarrier to the next. */
static cf crs_turn(const cl_lte_t *c, int ls, int le, double a)
{
    cf f = {0, 0};
    for (int p = 0; p < 2; p++) {
        for (int l = ls; l + 4 < le; l++) {
            if (l % 7 || !have[l] || !have[l + 4]) {
                continue;
            }
            const int va = (crs_v(p, l) + c->pci % 6) % 6;
            const int vb = (crs_v(p, l + 4) + c->pci % 6) % 6;
            const cf q = rot(-a * (vb - va));
            for (int i = 0; i < 2 * c->nrb; i++) {
                const cf x = mul(mulc(s_crs[p][l + 4][i], s_crs[p][l][i]), q);
                f.re += x.re;
                f.im += x.im;
            }
        }
    }
    return f;
}

/* Port p's channel where its reference signals are: hs at subcarriers ks, each
 * the mean of its symbols, of which the most are in *most. Returns how many. */
static int crs_mean(const cl_lte_t *c, int p, int sf, int ls, int le, cf *hs, int16_t *ks, int *most)
{
    static cf bin[2][200];
    int8_t cnt[2] = {0, 0};
    int8_t vv[2] = {-1, -1};
    memset(bin, 0, sizeof bin);
    for (int l = ls; l < le; l++) {
        if (!have[l] || crs_v(p, l) < 0) {
            continue;
        }
        const int v = (crs_v(p, l) + c->pci % 6) % 6;
        const int w = v >= 3;
        vv[w] = v;
        cnt[w]++;
        crs_seq(2 * sf + l / 7, l % 7, c->pci, c->nrb, s_seq);
        for (int i = 0; i < 2 * c->nrb; i++) {
            const cf x = mulc(lte_row(l)[6 * i + v], s_seq[i]);
            bin[w][i].re += x.re;
            bin[w][i].im += x.im;
        }
    }
    int m = 0;
    for (int i = 0; i < 2 * c->nrb; i++) {
        for (int w = 0; w < 2; w++) {
            if (cnt[w]) {
                ks[m] = 6 * i + vv[w];
                hs[m++] = (cf){bin[w][i].re / cnt[w], bin[w][i].im / cnt[w]};
            }
        }
    }
    *most = cnt[0] > cnt[1] ? cnt[0] : cnt[1];
    return m;
}

float cl_lte_front(cl_lte_t *c, const int16_t *iq, int n, int part, int sf, double t0, double *tf, float *snr)
{
    static cf hs[800];
    static int16_t ks[800];
    float mr;
    float mi;
    float coh = 0;
    static const uint8_t A[4] = {0, 4, 8, 7};
    static const uint8_t B[4] = {5, 9, 13, 12};
    const int nrb = c->nrb;
    const int ls = c->msps == 16 ? 0 : A[part];
    const int le = c->msps == 16 ? 14 : B[part];
    cl_ofdm_init(c->msps, -6 * nrb, 12 * nrb + 1);
    cl_mean(iq, n, &mr, &mi);
    memset(have, 0, sizeof have);
    for (int pass = 0; pass < 2; pass++) {
        for (int l = ls; l < le; l++) {
            if (l % 7 == 0 || l % 7 == 4) {
                have[l] = lte_dem(c, iq, n, mr, mi, t0, l);
            }
        }
        float w;
        const cf s = crs_read(c, sf, ls, le, &w);
        coh = sqrtf(mag2(s)) / (w + 1e-9f);
        const double a = atan2(s.im, s.re) / 6;
        const cf f = crs_turn(c, ls, le, a);
        t0 -= a / (CL_2PI * 15e3);
        if (coh > .15f && (f.re || f.im)) {
            const double fz = atan2(f.im, f.re) / (CL_2PI * (cl_symbol_at(4) - cl_symbol_at(0)));
            c->ppm += (float)(fz / c->fc * 1e6) * (c->locked ? .5f : 1);
            c->ppm = clipf(c->ppm - c->ppm0, .45f) + c->ppm0;
        }
    }
    for (int l = ls; l < le; l++) {
        have[l] = lte_dem(c, iq, n, mr, mi, t0, l);
    }
    s_nv = 0;
    for (int p = 0; p < c->ports; p++) {
        int most;
        const int m = crs_mean(c, p, sf, ls, le, hs, ks, &most);
        if (!m) {
            return 0;
        }
        s_nv += cl_channel(hs, ks, m, 15, 0, 12 * nrb, H[p]) * most / c->ports;
    }
    float pw = 0;
    for (int i = 0; i < 12 * nrb; i++) {
        pw += mag2(H[0][i]) / (12 * nrb);
    }
    *tf = t0;
    *snr = 10 * log10f(pw / (s_nv + 1e-9f) + 1e-9f);
    return coh;
}
typedef struct {
    uint16_t k[4];
    uint8_t l, used;
    uint16_t k0;
} reg_t;
static int cmap(const cl_lte_t *c, reg_t *R)
{
    int m = 0;
    const int vo = c->pci % 3;
    const int n1 = c->ports == 4 ? 2 : 3;
    for (int prb = 0; prb < c->nrb; prb++) {
        int j[3] = {0, 0, 0};
        for (int jm = 0; jm < 3; jm++) {
            for (int l = 0; l < 3; l++) {
                const int nn = (const int[]){2, n1, 3}[l];
                if (nn == 2 && jm == 1) {
                    continue;
                }
                reg_t *r = &R[m++];
                r->l = l;
                r->used = 0;
                const int w = nn == 2 ? 6 : 4;
                r->k0 = 12 * prb + j[l]++ * w;
                int o = 0;
                for (int i = 0; i < w; i++) {
                    if (nn == 3 || i % 3 != vo) {
                        r->k[o++] = r->k0 + i;
                    }
                }
            }
        }
    }
    return m;
}
static int alam(const cf *y, cf *const *h, int ports, int n, float nv, float *e)
{
    if (ports == 1) {
        for (int i = 0; i < n; i++) {
            const cf z = mulc(y[i], h[0][i]);
            e[2 * i] = clipf(z.re * 2.8f / nv, 20);
            e[2 * i + 1] = clipf(z.im * 2.8f / nv, 20);
        }
        return 2 * n;
    }
    for (int i = 0; i + 1 < n; i += 2) {
        const int a = ports == 4 && (i & 2) ? 1 : 0;
        const int b = ports == 4 ? a + 2 : 1;
        const cf c0 = {(h[a][i].re + h[a][i + 1].re) / 2, (h[a][i].im + h[a][i + 1].im) / 2};
        const cf c1 = {(h[b][i].re + h[b][i + 1].re) / 2, (h[b][i].im + h[b][i + 1].im) / 2};
        const cf p = mulc(y[i], c0);
        const cf q = mulc(c1, y[i + 1]);
        const cf r = mulc(y[i + 1], c0);
        const cf s = mulc(c1, y[i]);
        const float g = 2.8f / nv;
        e[2 * i] = clipf((p.re + q.re) * g, 20);
        e[2 * i + 1] = clipf((p.im + q.im) * g, 20);
        e[2 * i + 2] = clipf((r.re - s.re) * g, 20);
        e[2 * i + 3] = clipf((r.im - s.im) * g, 20);
    }
    return 2 * n;
}
int cl_lte_mib(const cl_lte_t *c, int *nrb, int *ng, int *ports)
{
    static cf y[240];
    static cf hh[4][240];
    cf *hp[4] = {hh[0], hh[1], hh[2], hh[3]};
    static float e[480];
    static float s[480];
    int m = 0;
    const int k0 = 6 * c->nrb - 36;
    for (int l = 7; l < 11; l++) {
        if (!have[l]) {
            return -1;
        }
        for (int k = 0; k < 72; k++) {
            if (l < 9 && k % 3 == c->pci % 3) {
                continue;
            }
            y[m] = lte_row(l)[k0 + k];
            for (int p = 0; p < c->ports; p++) {
                hh[p][m] = H[p][k0 + k];
            }
            m++;
        }
    }
    alam(y, hp, c->ports, 240, s_nv, e);
    gold_t g = cl_gold(c->pci);
    for (int f = 0; f < 4; f++) {
        for (int i = 0; i < 480; i++) {
            s[i] = gold_bit(&g) ? -e[i] : e[i];
        }
        uint8_t b[64];
        const int r = cl_conv_msg(s, 480, 24, b);
        int want = 0;
        if (c->ports == 4) {
            want = 0x5555;
        } else if (c->ports == 2) {
            want = 0xffff;
        }
        if (r != want) {
            continue;
        }
        static const uint8_t W[8] = {6, 15, 25, 50, 75, 100, 0, 0};
        static const uint8_t NGI[4] = {2, 3, 1, 4};
        *nrb = W[cl_bits(b, 3)];
        *ng = NGI[cl_bits(b + 4, 2)];
        *ports = c->ports;
        return *nrb ? (int)(cl_bits(b + 6, 8) << 2) | f : -1;
    }
    return -1;
}
/* TS 36.211 table 6.2.3.2-1. */
static int gap_1(int nrb)
{
    static const int8_t UP_TO[][2] = {{20, 8}, {27, 12}, {45, 18}, {64, 27}, {80, 32}};
    for (size_t i = 0; i < sizeof UP_TO / sizeof UP_TO[0]; i++) {
        if (nrb < UP_TO[i][0]) {
            return UP_TO[i][1];
        }
    }
    return 48;
}
static int gap_2(int nrb)
{
    return nrb < 64 ? 9 : 16;
}
static void gap_n(int nrb, int g, int *Ng, int *Nv)
{
    const int n = g ? gap_2(nrb) : gap_1(nrb);
    *Ng = n;
    *Nv = g ? nrb / (2 * n) * 2 * n : 2 * (n < nrb - n ? n : nrb - n);
}
static void dvrb(int s, int L, int nrb, int g, cl_dci_t *d)
{
    int Ng;
    int Nv;
    gap_n(nrb, g, &Ng, &Nv);
    const int Nt = g ? 2 * Ng : Nv;
    int P = 4;
    if (nrb < 27) {
        P = 2;
    } else if (nrb < 64) {
        P = 3;
    }
    const int rows = (Nt + 4 * P - 1) / (4 * P) * P;
    const int nul = 4 * rows - Nt;
    int M[32][4];
    int pos[110];
    int it = 0;
    int q = 0;
    for (int r = 0; r < rows; r++) {
        for (int c = 0; c < 4; c++) {
            M[r][c] = -1;
            if (r >= rows - nul / 2 && (c == 1 || c == 3)) {
                continue;
            }
            if (it < Nt) {
                M[r][c] = it++;
            }
        }
    }
    for (int c = 0; c < 4; c++) {
        for (int r = 0; r < rows; r++) {
            if (M[r][c] >= 0) {
                pos[M[r][c]] = q++;
            }
        }
    }
    memset(d->prb, 0, sizeof d->prb);
    for (int n = s; n < s + L; n++) {
        const int b = n / Nt * Nt;
        const int a = pos[n % Nt];
        const int a2 = (a + Nt / 2) % Nt;
        const int x = (a < Nt / 2 ? a : a + Ng - Nt / 2) + b;
        const int z = (a2 < Nt / 2 ? a2 : a2 + Ng - Nt / 2) + b;
        if (x < 110) {
            d->prb[0][x] = 1;
        }
        if (z < 110) {
            d->prb[1][z] = 1;
        }
    }
}
static bool riv(int v, int n, int *s, int *L)
{
    *L = v / n + 1;
    *s = v % n;
    if (*L + *s > n) {
        *L = n - *L + 2;
        *s = n - 1 - *s;
    }
    return *L > 0 && *s >= 0 && *L + *s <= n;
}
/* How many bits a start and a length out of n take. */
static int riv_bits(int n)
{
    int b = 0;
    while (1 << b < n * (n + 1) / 2) {
        b++;
    }
    return b;
}
/* TS 36.212 5.3.3.1.3 and 5.3.3.1.4: format 1A is as long as format 0, and
 * steps over the lengths table 5.3.3.1.2-1 keeps free. */
static int dci_len(int nrb, bool compact)
{
    if (compact) {
        int Ng;
        int Nv;
        gap_n(nrb, 0, &Ng, &Nv);
        return (nrb >= 50) + riv_bits(Nv / (nrb >= 50 ? 4 : 2)) + 5;
    }
    const int n = 15 + riv_bits(nrb);
    return n == 12 || n == 14 || n == 16 || n == 20 || n == 24 || n == 26 ? n + 1 : n;
}
static bool dci_read(const cl_lte_t *c, const uint8_t *b, bool compact, cl_dci_t *d)
{
    const int nrb = c->nrb;
    memset(d->prb, 0, sizeof d->prb);
    int Ng;
    int Nv;
    d->kind = compact;
    if (!compact) {
        const int nb = riv_bits(nrb);
        const int two = nrb >= 50; /* two gaps to choose from */
        d->dist = b[1];
        d->itbs = cl_bits(b + 2 + nb, 5);
        if (d->itbs > 26) {
            return false;
        }
        d->rv = cl_bits(b + 11 + nb, 2);
        d->tbs = CL_TBS3[2 * d->itbs + b[14 + nb]];
        if (d->dist) {
            const int g = two ? b[2] : 0;
            gap_n(nrb, g, &Ng, &Nv);
            if (!riv(cl_bits(b + 2 + two, nb - two), Nv, &d->rb, &d->n)) {
                return false;
            }
            dvrb(d->rb, d->n, nrb, g, d);
        } else {
            if (!riv(cl_bits(b + 2, nb), nrb, &d->rb, &d->n)) {
                return false;
            }
            for (int i = 0; i < d->n; i++) {
                d->prb[0][d->rb + i] = d->prb[1][d->rb + i] = 1;
            }
        }
        return d->tbs > 0;
    }
    const int two = nrb >= 50;
    const int unit = two ? 4 : 2;
    const int g = two ? b[0] : 0;
    gap_n(nrb, 0, &Ng, &Nv);
    const int n = riv_bits(Nv / unit); /* sized for the first gap */
    gap_n(nrb, g, &Ng, &Nv);
    const int nv = Nv / unit;
    if (!riv(cl_bits(b + two, n), nv, &d->rb, &d->n)) {
        return false;
    }
    d->rb *= unit;
    d->n *= unit;
    d->dist = 1;
    d->itbs = cl_bits(b + two + n, 5);
    d->tbs = CL_T1C[d->itbs];
    d->rv = (3 * (c->turn % 4) + 1) / 2 % 4; /* TS 36.321 5.3.1 */
    dvrb(d->rb, d->n, nrb, g, d);
    return true;
}
/* Marks the control region's groups that PCFICH (its four in pc) and PHICH take,
 * ng of PHICH's groups per eight resource blocks. */
static void dci_taken(const cl_lte_t *c, float ng, reg_t *R, int nr, int pc[4])
{
    static uint16_t p0[200];
    const int nrb = c->nrb;
    int n0 = 0;
    for (int i = 0; i < 4; i++) {
        const int k = (6 * (c->pci % (2 * nrb)) + (i * nrb / 2) * 6) % (12 * nrb);
        for (int j = 0; j < nr; j++) {
            if (R[j].l == 0 && R[j].k0 == k) {
                R[j].used = 1;
                pc[i] = j;
            }
        }
    }
    for (int j = 0; j < nr; j++) {
        if (R[j].l == 0 && !R[j].used) {
            p0[n0++] = j;
        }
    }
    const int ngr = (int)ceil(ng * nrb / 8 - 1e-4f);
    for (int m = 0; m < ngr; m++) {
        for (int i = 0; i < 3; i++) {
            R[p0[(c->pci + m + i * n0 / 3) % n0]].used = 1;
        }
    }
}

/* PCFICH: how many symbols the control region has, 1 to 3. y, hp and cc: room
 * for the symbols, their channels and their bits. */
static int dci_cfi(const cl_lte_t *c, int sf, const reg_t *R, const int *pc, cf *y, cf *const *hp, float *cc)
{
    for (int i = 0; i < 16; i++) {
        const reg_t *q = &R[pc[i / 4]];
        y[i] = lte_row(0)[q->k[i % 4]];
        for (int p = 0; p < c->ports; p++) {
            hp[p][i] = H[p][q->k[i % 4]];
        }
    }
    alam(y, hp, c->ports, 16, s_nv, cc);
    cl_descramble(cc, 32, (uint32_t)(sf + 1) * (2 * c->pci + 1) * 512 + c->pci);
    float sc[3] = {0};
    for (int i = 0; i < 32; i++) {
        for (int t = 0; t < 3; t++) {
            sc[t] += i % 3 == t ? cc[i] : -cc[i];
        }
    }
    const int best = sc[0] > sc[1] ? 0 : 1;
    return sc[best] > sc[2] ? best + 1 : 3;
}

/* PDCCH's groups in the order its bits go in; returns how many. */
static int dci_order(const cl_lte_t *c, const reg_t *R, int nr, int cfi, uint16_t *o)
{
    static uint16_t T[800];
    int M = 0;
    int k = 0;
    for (int j = 0; j < nr; j++) {
        if (R[j].l < cfi && !R[j].used) {
            T[M++] = j;
        }
    }
    if (!M) {
        return 0;
    }
    const int rows = (M - 1) / 32 + 1;
    const int nd = 32 * rows - M;
    for (int j = 0; j < 32; j++) {
        for (int i = 0; i < rows; i++) {
            const int m = 32 * i + CL_CPERM[j] - nd;
            if (m >= 0) {
                o[m] = T[((k - c->pci) % M + M) % M];
                k++;
            }
        }
    }
    return M;
}

/* A message for everybody in the ncce elements of cc. */
static bool dci_search(const cl_lte_t *c, const float *cc, int ncce, cl_dci_t *d)
{
    const int size[2] = {dci_len(c->nrb, false), dci_len(c->nrb, true)};
    for (int al = 8; al >= 4; al -= 4) {
        for (int s = 0; s + al <= ncce; s += al) {
            for (int z = 0; z < 2; z++) {
                uint8_t b[64];
                if (cl_conv_msg(cc + 72 * s, 72 * al, size[z], b) == 0xffff && dci_read(c, b, z, d)) {
                    d->al = al;
                    return true;
                }
            }
        }
    }
    return false;
}

bool cl_lte_dci(cl_lte_t *c, int sf, cl_dci_t *d)
{
    static reg_t R[800];
    static cf y[576];
    static cf hh[4][576];
    cf *hp[4] = {hh[0], hh[1], hh[2], hh[3]};
    static uint16_t o[800];
    static float cc[1152];
    for (int l = 0; l < 3; l++) {
        if (!have[l]) {
            return false;
        }
    }
    for (int gi = c->ng ? c->ng - 1 : 0; gi < (c->ng ? c->ng : 4); gi++) {
        static const float NG[4] = {1, 1 / 6.f, .5f, 2};
        const int nr = cmap(c, R);
        int pc[4] = {0};
        dci_taken(c, NG[gi], R, nr, pc);
        const int cfi = dci_cfi(c, sf, R, pc, y, hp, cc);
        const int M = dci_order(c, R, nr, cfi, o);
        const int ncce = M / 9 < 16 ? M / 9 : 16;
        for (int i = 0; i < ncce * 9; i++) {
            for (int j = 0; j < 4; j++) {
                const reg_t *q = &R[o[i]];
                y[4 * i + j] = lte_row(q->l)[q->k[j]];
                for (int p = 0; p < c->ports; p++) {
                    hh[p][4 * i + j] = H[p][q->k[j]];
                }
            }
        }
        alam(y, hp, c->ports, ncce * 36, s_nv, cc);
        cl_descramble(cc, ncce * 72, sf * 512 + c->pci);
        if (dci_search(c, cc, ncce, d)) {
            d->cfi = cfi;
            c->ng = gi + 1;
            return true;
        }
    }
    return false;
}
/* Whether subcarrier k of symbol l is a reference signal's, on a symbol that has
 * them. */
static inline bool crs_at(const cl_lte_t *c, int l, int k)
{
    if (c->ports == 1) {
        return (k + (l % 7 ? 3 : 0)) % 6 == c->pci % 6;
    }
    return k % 3 == c->pci % 3;
}

static int pdsch(const cl_lte_t *c, int sf, const cl_dci_t *d, int cfi, float *e)
{
    int o = 0;
    static cf y[1200];
    static cf hh[4][1200];
    cf *hp[4] = {hh[0], hh[1], hh[2], hh[3]};
    const int mid = 6 * c->nrb;
    for (int l = cfi; l < 14; l++) {
        int m = 0;
        const bool cr = l % 7 == 0 || l % 7 == 4 || (l % 7 == 1 && c->ports == 4);
        const bool hole = (sf == 5 && (l == 5 || l == 6)) || (sf == 0 && l >= 5 && l <= 10);
        const cf *g = lte_row(l);
        for (int k = 0; k < 12 * c->nrb; k++) {
            if (!d->prb[l / 7][k / 12]) {
                k += 11; /* the whole block is another's */
                continue;
            }
            if ((cr && crs_at(c, l, k)) || (hole && k >= mid - 36 && k < mid + 36)) {
                continue;
            }
            if (have[l]) {
                y[m] = g[k];
                for (int p = 0; p < c->ports; p++) {
                    hh[p][m] = H[p][k];
                }
            }
            m++;
        }
        if (have[l]) {
            alam(y, hp, c->ports, m, s_nv, e + o);
        } else {
            memset(e + o, 0, 2 * m * 4);
        }
        o += 2 * m;
    }
    cl_descramble(e, o, (0xffffu << 14) + sf * 512 + c->pci);
    return o;
}
int cl_lte_msg(cl_lte_t *c, int sf, const cl_dci_t *d, cl_msg_t *m, uint8_t *out)
{
    static float e[33600];
    static float sb[3][CL_TURBO_MAX];
    static float bb[3][CL_TURBO_MAX];
    const size_t sz = 3 * CL_TURBO_MAX * 4;
    if (d) {
        if (m->tbs && m->tbs != d->tbs) {
            return 0;
        }
        if (d->tbs + 24 > CL_TURBO_MAX - 4) {
            return 0;
        }
        m->tbs = d->tbs;
        bool in = false;
        for (int i = 0; i < m->na; i++) {
            in |= m->al[i].rv == d->rv && !memcmp(m->al[i].prb, d->prb, sizeof d->prb);
        }
        if (!in && m->na < 6) {
            m->al[m->na++] = *d;
        }
    }
    if (!m->tbs) {
        return 0;
    }
    int K = 0;
    for (int i = 0; !K; i++) {
        if (CL_CB[i] >= m->tbs + 24) {
            K = CL_CB[i];
        }
    }
    float *acc = (float *)m->acc;
    float *s = (float *)sb;
    float best = -2;
    float na = 0;
    for (int i = 0; i < 3 * CL_TURBO_MAX; i++) {
        na += acc[i] * acc[i];
    }
    for (int a = 0; a < (d ? 1 : m->na); a++) {
        const cl_dci_t *q = d ? d : &m->al[a];
        for (int f = d ? d->cfi : 1; f <= (d ? d->cfi : 3); f++) {
            const int E = pdsch(c, sf, q, f, e);
            memset(sb, 0, sz);
            cl_turbo_soft(e, E, K, q->rv, sb);
            float x = 0;
            float w = 0;
            for (int i = 0; i < 3 * CL_TURBO_MAX; i++) {
                x += s[i] * acc[i];
                w += s[i] * s[i];
            }
            x /= sqrtf(na * w) + 1e-9f;
            if (x > best) {
                best = x;
                memcpy(bb, sb, sz);
            }
        }
    }
    if (!d && best < .05f) {
        return 0;
    }
    for (int i = 0; i < 3 * CL_TURBO_MAX; i++) {
        acc[i] += ((float *)bb)[i];
    }
    m->used++;
    const int it = cl_turbo(m->acc, m->tbs, K, out);
    return it ? m->tbs : 0;
}
