/* 5G (NR, 15 kHz) broadcast channels: PBCH, PDCCH of CORESET 0, PDSCH (cl_nr.h). */
#include <math.h>
#include <string.h>

#include "cl_code.h"
#include "cl_dsp.h"
#include "cl_nr.h"
#include "cl_tables.h"

/* The seed of the PDCCH and PDSCH pilots (CL_TS 38.211 7.4.1.1.1, 7.4.1.3.1). */
static uint32_t cinit_dmrs(int ns, int l, int id)
{
    return (
        uint32_t)((((uint64_t)1 << 17) * (14 * ns + l + 1) * (2 * id + 1) + (uint64_t)2 * id) & 0x7fffffff);
}
enum {
    NR_NB = 48,  /* CORESET 0's resource blocks */
    NR_NK = 576, /* and subcarriers */
};
/* Pilots with their sequence taken off, and their subcarriers. */
static cf s_h[288];
static int16_t s_dk[288];

/* Where a message is: its symbols, blocks and pilots' symbols. */
typedef struct {
    int S, NL; /* first symbol and how many */
    int s, L;  /* first block and how many */
    int dm[3], nd;
} pdsch_t;

/* PDCCH's one candidate in symbol q->sym, already in the grid: its 39 bits. */
static bool nr_pdcch(const cl_nr_t *q, int ns, uint8_t *d)
{
    static float ll[8][108];
    static float e[864];
    const int pci = q->pci;
    gold_t g = cl_gold(cinit_dmrs(ns, q->sym, pci));
    const cf *g0 = cl_grid + q->sym * CL_ROW;
    int f[8];
    for (int i = 0; i < 144; i++) {
        s_dk[i] = 12 * (i / 3) + 1 + 4 * (i % 3);
        s_h[i] = mulc(g0[s_dk[i]], qp(&g));
    }
    for (int c = 0; c < 4; c++) {
        for (int r = 0; r < 2; r++) {
            f[c * 2 + r] = (r * 4 + c + pci) % 8;
        }
    }
    for (int j = 0; j < 8; j++) {
        const int b = f[j];
        cf hh[72];
        const float nv = cl_channel(s_h + 18 * b, s_dk + 18 * b, 18, 12, 72 * b, 72 * b + 72, hh);
        int o = 0;
        for (int k = 0; k < 72; k++) {
            if (k % 4 != 1) {
                const cf z = mulc(g0[72 * b + k], hh[k]);
                ll[b][o++] = clipf(z.re * 2.8f / nv, 30);
                ll[b][o++] = clipf(z.im * 2.8f / nv, 30);
            }
        }
    }
    bool ok = false;
    for (int c = 0; c < 3 && !ok; c++) {
        const int al = c ? 4 : 8;
        const int s = c == 2 ? 4 : 0;
        int o = 0;
        for (int b = 0; b < 8; b++) {
            for (int j = s; j < s + al; j++) {
                if (f[j] == b) {
                    memcpy(e + o, ll[b], sizeof ll[b]);
                    o += 108;
                }
            }
        }
        cl_descramble(e, o, pci);
        ok = cl_polar_msg(e, o, 63, true, d);
    }
    return ok;
}

/* The symbols a and its pilots take, from the message's row tda. */
static void nr_symbols(const cl_nr_t *q, bool si, int tda, pdsch_t *a)
{
    static const int8_t TD[16][3] = {{0, 3, 11}, {0, 3, 9}, {0, 3, 8}, {0, 3, 6}, {0, 3, 4}, {1, 10, 4},
        {1, 6, 4}, {1, 5, 7}, {1, 5, 2}, {1, 9, 2}, {1, 12, 2}, {0, 1, 13}, {0, 1, 6}, {0, 2, 4}, {1, 4, 7},
        {1, 8, 4}};
    a->S = TD[tda][1];
    a->NL = TD[tda][2];
    int typeB = TD[tda][0];
    if (si && q->tda[tda][1]) {
        a->S = q->tda[tda][0];
        a->NL = q->tda[tda][1];
        typeB = q->tda_b[tda];
    }
    a->nd = 0;
    if (typeB) {
        a->dm[a->nd++] = a->S;
        if (a->NL == 7) {
            a->dm[a->nd++] = a->S + 4;
        }
        return;
    }
    const int ld = a->S + a->NL;
    a->dm[a->nd++] = q->dmrs;
    if (ld == 8 || ld == 9) {
        a->dm[a->nd++] = 7;
    } else if (ld >= 10 && ld <= 12) {
        a->dm[a->nd++] = 6;
        a->dm[a->nd++] = 9;
    } else if (ld >= 13) {
        a->dm[a->nd++] = 7;
        a->dm[a->nd++] = 11;
    }
}

/* The message's bits (CL_TS 38.214 5.1.3.2); -1 past the small sizes' table. */
static int nr_size(const pdsch_t *a, int mcs)
{
    const int nre = 12 * a->NL - 12 * a->nd;
    const float R = CL_NMCS[mcs] / 1024.f;
    const float ni = (nre < 156 ? nre : 156) * a->L * R * 2;
    if (ni > 3824) {
        return -1;
    }
    int nn = 3;
    while ((float)(1 << (nn + 7)) <= ni) {
        nn++;
    }
    int want = (int)(ni / (1 << nn)) << nn;
    if (want < 24) {
        want = 24;
    }
    for (int i = 0; i < (int)(sizeof CL_NTBS / sizeof CL_NTBS[0]); i++) {
        if (CL_NTBS[i] >= want) {
            return CL_NTBS[i];
        }
    }
    return 0;
}

/* The channel at each of a's pilot symbols, into H; returns the noise. */
static float nr_channel(const cl_nr_t *q, int ns, bool si, const pdsch_t *a, cf (*H)[NR_NK])
{
    float nv = 0;
    for (int i = 0; i < a->nd; i++) {
        gold_t w = cl_gold(cinit_dmrs(ns, a->dm[i], q->pci));
        for (int k = 0; k < 6 * (a->s + (si ? q->crb : 0)); k++) {
            qp(&w); /* SIB1's count from CORESET 0, the other messages' from point A */
        }
        const cf ph = rot(CL_2PI * fmod(q->fc * cl_symbol_at(a->dm[i]), 1));
        for (int k = 0; k < 6 * a->L; k++) {
            s_dk[k] = 12 * a->s + 2 * k;
            s_h[k] = mul(mulc(cl_grid[a->dm[i] * CL_ROW + s_dk[k]], qp(&w)), ph);
        }
        nv += cl_channel(s_h, s_dk, 6 * a->L, 12, 12 * a->s, 12 * (a->s + a->L), H[i]) / a->nd;
    }
    return nv;
}

/* The likelihoods of a's bits, the channel between pilots in a straight line. */
static void nr_bits(const cl_nr_t *q, const pdsch_t *a, cf (*H)[NR_NK], float nv, float *llr)
{
    int o = 0;
    const float gn = 2.8f / nv;
    for (int l = a->S; l < a->S + a->NL; l++) {
        int lo = 0;
        int hi = a->nd - 1;
        bool is = false;
        for (int i = 0; i < a->nd; i++) {
            if (a->dm[i] == l) {
                is = true;
            }
            if (a->dm[i] <= l) {
                lo = i;
            }
        }
        for (int i = a->nd - 1; i >= 0; i--) {
            if (a->dm[i] >= l) {
                hi = i;
            }
        }
        if (is) {
            continue;
        }
        const float w = hi <= lo ? 0 : (float)(l - a->dm[lo]) / (a->dm[hi] - a->dm[lo]);
        const cf ph = rot(CL_2PI * fmod(q->fc * cl_symbol_at(l), 1));
        for (int k = 0; k < 12 * a->L; k++) {
            const cf x = H[lo][k];
            const cf y = H[hi][k];
            const cf c = {x.re + (y.re - x.re) * w, x.im + (y.im - x.im) * w};
            const cf z = mulc(mul(cl_grid[l * CL_ROW + 12 * a->s + k], ph), c);
            llr[o++] = clipf(z.re * gn, 20);
            llr[o++] = clipf(z.im * gn, 20);
        }
    }
}

/* The code's lifting size for B bits (CL_TS 38.212 5.2.2, base graph 2). */
static int nr_lifting(int B)
{
    int kb = 6;
    if (B > 640) {
        kb = 10;
    } else if (B > 560) {
        kb = 9;
    } else if (B > 192) {
        kb = 8;
    }
    int Z = 1000;
    for (int a = 2; a < 16; a += a == 2 ? 1 : 2) {
        for (int z = a; z <= 384; z *= 2) {
            if (kb * z >= B && z < Z) {
                Z = z;
            }
        }
    }
    return Z;
}

/* Adds the NE likelihoods to acc from place p of its Ncb round, past the filler,
 * deinterleaving as it goes: even bits first half. */
static void nr_combine(float *acc, int Ncb, int p, int B, int Z, const float *llr, int NE)
{
    const int h2 = NE / 2;
    for (int i = 0; i < NE; i++) {
        while (p + 2 * Z >= B && p < 8 * Z) {
            if (++p == Ncb) {
                p = 0;
            }
        }
        acc[p] += llr[i < h2 ? 2 * i : 2 * (i - h2) + 1];
        if (++p == Ncb) {
            p = 0;
        }
    }
}

int cl_nr_slot(const cl_nr_t *q, const int16_t *iq, int n, double start, int ns, bool si, bool keep,
    cl_nr_dci_t *D, uint8_t *out)
{
    static float llr[2 * NR_NK * 13];
    static float acc[50 * 384];
    static cf H[3][NR_NK];
    const int sym = q->sym;
    const double cfo = q->ppm * 1e-6 * q->fc;
    float mr;
    float mi;
    cl_ofdm_init(16, -288, NR_NK);
    cl_mean(iq, n, &mr, &mi);
    if (!cl_ofdm_symbol(iq, n, mr, mi, start + cl_symbol_at(sym) * 16e6, 6, cfo, cl_grid + sym * CL_ROW)) {
        return 0;
    }
    uint8_t d[39];
    const bool ok = nr_pdcch(q, ns, d);
    memset(D, 0, sizeof *D);
    D->found = ok;
    if (!ok) {
        return 0;
    }
    D->si = d[23];
    if (D->si != si) {
        return 0;
    }
    const int riv = cl_bits(d, 11);
    const int tda = cl_bits(d + 11, 4);
    const int inter = d[15];
    const int mcs = cl_bits(d + 16, 5);
    const int rv = cl_bits(d + 21, 2);
    pdsch_t a = {.s = riv % NR_NB, .L = riv / NR_NB + 1};
    if (a.L + a.s > NR_NB) {
        a.L = NR_NB - a.L + 2;
        a.s = NR_NB - 1 - a.s;
    }
    if (inter || mcs > 9) {
        return -1; /* interleaved, or a rate past QPSK's: not read */
    }
    nr_symbols(q, si, tda, &a);
    const int A = nr_size(&a, mcs);
    if (A < 0) {
        return -1;
    }
    D->tbs = A;
    for (int l = a.S; l < a.S + a.NL; l++) {
        if (l == sym) {
            continue;
        }
        if (!cl_ofdm_symbol(iq, n, mr, mi, start + cl_symbol_at(l) * 16e6, 6, cfo, cl_grid + l * CL_ROW)) {
            return 0;
        }
    }
    const float nv = nr_channel(q, ns, si, &a, H);
    nr_bits(q, &a, H, nv, llr);
    const int NE = 24 * a.L * (a.NL - a.nd);
    cl_descramble(llr, NE, (0xffffu << 15) + q->pci);
    const int B = A + 16;
    const int Z = nr_lifting(B);
    const int Ncb = 50 * Z;
    static const uint8_t K0[4] = {0, 13, 25, 43};
    static int kept;
    if (!keep || kept != A) {
        memset(acc, 0, Ncb * 4);
    }
    kept = A;
    nr_combine(acc, Ncb, K0[rv] * Z, B, Z, llr, NE);
    return cl_ldpc(acc, Ncb, B, A, Z, out) ? A : 0;
}
/* The block's number whose pilots (subcarriers k from b0, symbol l's from
 * at[l - 1]) turn most alike; coh: how much. */
static int nr_block(int pci, int b0, const int16_t *k, const int *at, float *coh)
{
    int bi = 0;
    float bs = -1;
    for (int ib = 0; ib < 8; ib++) {
        gold_t g = cl_gold((uint32_t)(ib + 1) * (pci / 4 + 1) * 2048 + (ib + 1) * 64 + pci % 4);
        cf a = {0, 0};
        cf u = {0, 0};
        float w = 0;
        for (int l = 1; l < 4; l++) {
            for (int i = at[l - 1]; i < at[l]; i++) {
                const cf x = mulc(cl_grid[l * CL_ROW + b0 + k[i]], qp(&g));
                if (i > at[l - 1] && k[i] - k[i - 1] == 4) {
                    const cf z = mulc(x, u);
                    a.re += z.re;
                    a.im += z.im;
                    w += sqrtf(mag2(z));
                }
                u = x;
            }
        }
        const float c = sqrtf(mag2(a)) / (w + 1e-9f);
        if (c > bs) {
            bs = c;
            bi = ib;
        }
    }
    *coh = bs;
    return bi;
}

bool cl_nr_mib(const int16_t *iq, int n, double p, int pci, int ssb_bin, double cfo, cl_nr_mib_t *o)
{
    cl_ofdm_init(16, -288, 576);
    float mr;
    float mi;
    cl_mean(iq, n, &mr, &mi);
    const int b0 = 288 + ssb_bin - 120;
    const int v = pci % 4;
    for (int l = 1; l < 4; l++) {
        if (!cl_ofdm_symbol(iq, n, mr, mi, p + l * 2192 * CL_TS * 16e6, 6, cfo, cl_grid + l * CL_ROW)) {
            return false;
        }
    }
    static cf h[144];
    static cf H[240];
    static int16_t k[144];
    int at[4];
    int m = 0;
    for (int l = 1; l < 4; l++) {
        at[l - 1] = m;
        for (int q = v; q < 240; q += 4) {
            if (l != 2 || q < 48 || q >= 192) {
                k[m++] = q;
            }
        }
    }
    at[3] = m;
    float bs;
    const int bi = nr_block(pci, b0, k, at, &bs);
    static float e[864];
    int ne = 0;
    gold_t g = cl_gold((uint32_t)(bi + 1) * (pci / 4 + 1) * 2048 + (bi + 1) * 64 + pci % 4);
    for (int l = 1; l < 4; l++) {
        for (int i = at[l - 1]; i < at[l]; i++) {
            h[i] = mulc(cl_grid[l * CL_ROW + b0 + k[i]], qp(&g));
        }
        const float nv = cl_channel(h + at[l - 1], k + at[l - 1], at[l] - at[l - 1], 10, 0, 240, H);
        for (int q = 0; q < 240; q++) {
            if (q % 4 != v && (l != 2 || q < 48 || q >= 192)) {
                const cf z = mulc(cl_grid[l * CL_ROW + b0 + q], H[q]);
                e[ne++] = clipf(z.re * 2.8f / nv, 40);
                e[ne++] = clipf(z.im * 2.8f / nv, 40);
            }
        }
    }
    g = cl_gold(pci);
    for (int i = 0; i < 864 * (bi & 3); i++) {
        gold_bit(&g);
    }
    for (int i = 0; i < 864; i++) {
        if (gold_bit(&g)) {
            e[i] = -e[i];
        }
    }
    uint8_t a[32];
    o->coh = bs;
    o->ssb = bi & 3;
    if (ne != 864 || !cl_polar_msg(e, 864, 56, false, a)) {
        return false;
    }
    const int s3 = a[CL_POLG[7]];
    const int s2 = a[CL_POLG[8]];
    g = cl_gold(pci);
    for (int i = 0; i < 29 * (2 * s3 + s2); i++) {
        gold_bit(&g);
    }
    o->half = a[CL_POLG[10]];
    for (int i = 0; i < 32; i++) {
        if (i != CL_POLG[7] && i != CL_POLG[8] && i != CL_POLG[10]) {
            a[i] ^= gold_bit(&g);
        }
    }
    int sfn = 0;
    for (int i = 0; i < 10; i++) {
        sfn = sfn << 1 | a[CL_POLG[i]];
    }
    o->sfn = sfn;
    /* The rest of the MIB (CL_TS 38.331): a[] is still in the interleaver's order. */
    uint8_t m2[24];
    int js = 0;
    int jo = 14;
    for (int i = 0; i < 24; i++) {
        m2[i] = a[CL_POLG[i >= 1 && i <= 6 ? js++ : jo++]];
    }
    o->kssb = a[CL_POLG[11]] << 4 | (int)cl_bits(m2 + 8, 4);
    o->scs30 = m2[7];
    o->coreset = (int)cl_bits(m2 + 13, 4);
    o->search = (int)cl_bits(m2 + 17, 4);
    o->barred = !m2[21];
    o->dmrs = m2[12] ? 3 : 2;
    return true;
}
