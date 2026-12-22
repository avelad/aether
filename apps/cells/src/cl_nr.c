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
    return (uint32_t)((((uint64_t)1 << 17) * (14 * ns + l + 1) * (2 * id + 1) + 2 * id) & 0x7fffffff);
}
int cl_nr_slot(const cl_nr_t *q, const int16_t *iq, int n, double start, int ns, bool si, bool keep,
    cl_nr_dci_t *D, uint8_t *out)
{
    enum {
        NB = 48,
        NK = 576
    };
    static float ll[8][108], e[864], llr[2 * NK * 13], acc[50 * 384];
    static cf h[288], H[3][NK];
    static int16_t dk[288];
    const int pci = q->pci, sym = q->sym;
    const double fc = q->fc, cfo = q->ppm * 1e-6 * fc;
    float mr, mi;
    cl_ofdm_init(16, -288, NK);
    cl_mean(iq, n, &mr, &mi);
    if (!cl_ofdm_symbol(iq, n, mr, mi, start + cl_symbol_at(sym) * 16e6, 6, cfo, cl_grid + sym * CL_ROW)) {
        return 0;
    }
    gold_t g = cl_gold(cinit_dmrs(ns, sym, pci));
    const cf *g0 = cl_grid + sym * CL_ROW;
    int f[8];
    for (int i = 0; i < 144; i++) {
        dk[i] = 12 * (i / 3) + 1 + 4 * (i % 3);
        h[i] = mulc(g0[dk[i]], qp(&g));
    }
    for (int c = 0; c < 4; c++) {
        for (int r = 0; r < 2; r++) {
            f[c * 2 + r] = (r * 4 + c + pci) % 8;
        }
    }
    for (int j = 0; j < 8; j++) {
        const int b = f[j];
        cf hh[72];
        const float nv = cl_channel(h + 18 * b, dk + 18 * b, 18, 12, 72 * b, 72 * b + 72, hh);
        int o = 0;
        for (int k = 0; k < 72; k++) {
            if (k % 4 != 1) {
                const cf z = mulc(g0[72 * b + k], hh[k]);
                ll[b][o++] = clipf(z.re * 2.8f / nv, 30);
                ll[b][o++] = clipf(z.im * 2.8f / nv, 30);
            }
        }
    }
    uint8_t d[39];
    bool ok = false;
    for (int c = 0; c < 3 && !ok; c++) {
        const int al = c ? 4 : 8, s = c == 2 ? 4 : 0;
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
    memset(D, 0, sizeof *D);
    D->found = ok;
    if (!ok) {
        return 0;
    }
    D->si = d[23];
    if (D->si != si) {
        return 0;
    }
    const int riv = cl_bits(d, 11), tda = cl_bits(d + 11, 4), inter = d[15], mcs = cl_bits(d + 16, 5),
              rv = cl_bits(d + 21, 2);
    int L = riv / NB + 1, s = riv % NB;
    if (L + s > NB) {
        L = NB - L + 2;
        s = NB - 1 - s;
    }
    static const int8_t TD[16][3] = {{0, 3, 11}, {0, 3, 9}, {0, 3, 8}, {0, 3, 6}, {0, 3, 4}, {1, 10, 4},
        {1, 6, 4}, {1, 5, 7}, {1, 5, 2}, {1, 9, 2}, {1, 12, 2}, {0, 1, 13}, {0, 1, 6}, {0, 2, 4}, {1, 4, 7},
        {1, 8, 4}};
    if (inter || mcs > 9) {
        return -1; /* interleaved, or a rate past QPSK's: not read */
    }
    int S = TD[tda][1], NL = TD[tda][2], typeB = TD[tda][0];
    if (si && q->tda[tda][1]) {
        S = q->tda[tda][0];
        NL = q->tda[tda][1];
        typeB = q->tda_b[tda];
    }
    int dm[3], nd = 0;
    if (!typeB) {
        const int ld = S + NL;
        dm[nd++] = q->dmrs;
        if (ld == 8 || ld == 9) {
            dm[nd++] = 7;
        } else if (ld >= 10 && ld <= 12) {
            dm[nd++] = 6;
            dm[nd++] = 9;
        } else if (ld >= 13) {
            dm[nd++] = 7;
            dm[nd++] = 11;
        }
    } else {
        dm[nd++] = S;
        if (NL == 7) {
            dm[nd++] = S + 4;
        }
    }
    const int nre = 12 * NL - 12 * nd;
    const float R = CL_NMCS[mcs] / 1024.f, ni = (nre < 156 ? nre : 156) * L * R * 2;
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
    int A = 0;
    for (int i = 0; i < (int)(sizeof CL_NTBS / sizeof CL_NTBS[0]); i++) {
        if (CL_NTBS[i] >= want) {
            A = CL_NTBS[i];
            break;
        }
    }
    D->tbs = A;
    for (int l = S; l < S + NL; l++) {
        if (l == sym) {
            continue;
        }
        if (!cl_ofdm_symbol(iq, n, mr, mi, start + cl_symbol_at(l) * 16e6, 6, cfo, cl_grid + l * CL_ROW)) {
            return 0;
        }
    }
    float nv = 0;
    for (int i = 0; i < nd; i++) {
        gold_t w = cl_gold(cinit_dmrs(ns, dm[i], pci));
        for (int k = 0; k < 6 * (s + (si ? q->crb : 0)); k++) {
            qp(&w); /* SIB1's count from CORESET 0, the other messages' from point A */
        }
        const cf ph = rot(CL_2PI * fmod(fc * cl_symbol_at(dm[i]), 1));
        for (int k = 0; k < 6 * L; k++) {
            dk[k] = 12 * s + 2 * k;
            h[k] = mul(mulc(cl_grid[dm[i] * CL_ROW + dk[k]], qp(&w)), ph);
        }
        nv += cl_channel(h, dk, 6 * L, 12, 12 * s, 12 * (s + L), H[i]) / nd;
    }
    const int NE = 24 * L * (NL - nd), h2 = NE / 2;
    int o = 0;
    const float gn = 2.8f / nv; /* deinterleave as we go: even bits first half */
    for (int l = S; l < S + NL; l++) {
        int lo = 0, hi = nd - 1;
        bool is = false;
        for (int i = 0; i < nd; i++) {
            if (dm[i] == l) {
                is = true;
            }
            if (dm[i] <= l) {
                lo = i;
            }
        }
        for (int i = nd - 1; i >= 0; i--) {
            if (dm[i] >= l) {
                hi = i;
            }
        }
        if (is) {
            continue;
        }
        const float w = hi <= lo ? 0 : (float)(l - dm[lo]) / (dm[hi] - dm[lo]);
        const cf ph = rot(CL_2PI * fmod(fc * cl_symbol_at(l), 1));
        for (int k = 0; k < 12 * L; k++) {
            const cf a = H[lo][k], b = H[hi][k], c = {a.re + (b.re - a.re) * w, a.im + (b.im - a.im) * w};
            const cf z = mulc(mul(cl_grid[l * CL_ROW + 12 * s + k], ph), c);
            llr[o++] = clipf(z.re * gn, 20);
            llr[o++] = clipf(z.im * gn, 20);
        }
    }
    cl_descramble(llr, NE, (0xffffu << 15) + pci);
    const int B = A + 16, kb = B > 640 ? 10 : B > 560 ? 9 : B > 192 ? 8 : 6;
    int Z = 1000;
    for (int a = 2; a < 16; a += a == 2 ? 1 : 2) {
        for (int z = a; z <= 384; z *= 2) {
            if (kb * z >= B && z < Z) {
                Z = z;
            }
        }
    }
    const int Ncb = 50 * Z;
    static const uint8_t K0[4] = {0, 13, 25, 43};
    int p = K0[rv] * Z;
    static int kept;
    if (!keep || kept != A) {
        memset(acc, 0, Ncb * 4);
    }
    kept = A;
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
    return cl_ldpc(acc, Ncb, B, A, Z, out) ? A : 0;
}
bool cl_nr_mib(const int16_t *iq, int n, double p, int pci, int ssb_bin, double cfo, cl_nr_mib_t *o)
{
    cl_ofdm_init(16, -288, 576);
    float mr, mi;
    cl_mean(iq, n, &mr, &mi);
    const int b0 = 288 + ssb_bin - 120, v = pci % 4;
    for (int l = 1; l < 4; l++) {
        if (!cl_ofdm_symbol(iq, n, mr, mi, p + l * 2192 * CL_TS * 16e6, 6, cfo, cl_grid + l * CL_ROW)) {
            return false;
        }
    }
    static cf h[144], H[240];
    static int16_t k[144];
    int at[4], m = 0, bi = 0;
    float bs = -1;
    for (int l = 1; l < 4; l++) {
        at[l - 1] = m;
        for (int q = v; q < 240; q += 4) {
            if (l != 2 || q < 48 || q >= 192) {
                k[m++] = q;
            }
        }
    }
    at[3] = m;
    for (int ib = 0; ib < 8; ib++) {
        gold_t g = cl_gold((uint32_t)(ib + 1) * (pci / 4 + 1) * 2048 + (ib + 1) * 64 + pci % 4);
        cf a = {0, 0}, u = {0, 0};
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
    const int s3 = a[CL_POLG[7]], s2 = a[CL_POLG[8]];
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
    int js = 0, jo = 14;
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
