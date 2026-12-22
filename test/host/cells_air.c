/* Invented cells (cells_air.h). */
#include "cells_air.h"

#include <complex.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "cl_tables.h"

typedef float complex cx;
#define TS (1.0 / 30.72e6)
#define PI 3.14159265358979323846

void air_put(air_msg_t *m, uint32_t v, int bits)
{
    while (bits--) {
        m->bits[m->n++] = bits < 32 ? v >> bits & 1 : 0;
    }
}

/* ---- sequences and codes ---- */

/* c(n), n < len (TS 36.211 7.2). */
static void gold(uint32_t init, uint8_t *c, int len)
{
    static uint8_t a[1600 + 40000 + 31], b[1600 + 40000 + 31];
    memset(a, 0, 31);
    a[0] = 1;
    for (int i = 0; i < 31; i++) {
        b[i] = init >> i & 1;
    }
    for (int i = 0; i < 1600 + len; i++) {
        a[i + 31] = a[i + 3] ^ a[i];
        b[i + 31] = b[i + 3] ^ b[i + 2] ^ b[i + 1] ^ b[i];
    }
    for (int i = 0; i < len; i++) {
        c[i] = a[i + 1600] ^ b[i + 1600];
    }
}
static cx qpsk(const uint8_t *b)
{
    return (cx)(((b[0] ? -1 : 1) + I * (b[1] ? -1 : 1)) * M_SQRT1_2);
}
static void crc_add(uint8_t *b, int n, uint32_t poly, int w, uint32_t start, uint32_t mask)
{
    uint32_t r = start;
    for (int i = 0; i < n; i++) {
        const uint32_t top = r >> (w - 1) & 1;
        r = r << 1 & (w == 32 ? ~0u : (1u << w) - 1);
        r ^= top ^ b[i] ? poly : 0;
    }
    r ^= mask;
    for (int i = 0; i < w; i++) {
        b[n + i] = r >> (w - 1 - i) & 1;
    }
}

/* ---- 4G ---- */

typedef struct {
    int nrb;
    cx a[4][14][1200]; /* a port's subcarriers, the lowest first */
} grid_t;
static grid_t s_g;

static int crs_k(int p, int l, int pci) /* -1: none there */
{
    const int ns = l / 7, s = l % 7;
    int v;
    if (p < 2) {
        if (s != 0 && s != 4) {
            return -1;
        }
        v = (p == 0) == (s == 0) ? 0 : 3;
    } else {
        if (s != 1) {
            return -1;
        }
        v = p == 2 ? 3 * ns : 3 + 3 * ns;
    }
    return (v + pci) % 6;
}
/* Is subcarrier k kept free for a reference signal of `ports` ports? */
static bool crs_at(int ports, int l, int k, int pci)
{
    for (int p = 0; p < ports; p++) {
        const int v = crs_k(p, l, pci);
        if (v >= 0 && k % 6 == v) {
            return true;
        }
    }
    return false;
}
/* n symbols onto the resource elements re (l * 1200 + k), over 1, 2 or 4 ports. */
static void map_div(int ports, const cx *x, const int *re, int n)
{
    for (int i = 0; i + 1 < n; i += 2) {
        cx *base = &s_g.a[0][0][0];
        const int port = 14 * 1200, a = ports == 4 && i & 2 ? 1 : 0, b = ports == 4 ? a + 2 : 1;
        if (ports == 1) {
            base[re[i]] = x[i];
            base[re[i + 1]] = x[i + 1];
            continue;
        }
        base[a * port + re[i]] = x[i] * (float)M_SQRT1_2;
        base[a * port + re[i + 1]] = x[i + 1] * (float)M_SQRT1_2;
        base[b * port + re[i]] = -conjf(x[i + 1]) * (float)M_SQRT1_2;
        base[b * port + re[i + 1]] = conjf(x[i]) * (float)M_SQRT1_2;
    }
}
static int modulate(uint8_t *b, int n, uint32_t init, cx *x)
{
    static uint8_t c[40000];
    gold(init, c, n);
    for (int i = 0; i < n; i++) {
        b[i] ^= c[i];
    }
    for (int i = 0; i < n / 2; i++) {
        x[i] = qpsk(b + 2 * i);
    }
    return n / 2;
}
/* Tail-biting code and rate matching (TS 36.212 5.1.3.1, 5.1.4.2). */
static void conv(const uint8_t *in, int D, uint8_t *out, int E)
{
    static const int G[3] = {0133, 0171, 0165};
    static uint8_t w[3 * 96];
    const int rows = (D + 31) / 32, K = 32 * rows, nul = K - D;
    for (int s = 0; s < 3; s++) {
        uint8_t d[96];
        for (int i = 0; i < D; i++) {
            int x = 0;
            for (int j = 0; j < 7; j++) {
                x ^= (G[s] >> (6 - j) & 1) & in[(i - j + D) % D];
            }
            d[i] = x;
        }
        for (int k = 0; k < K; k++) {
            const int i = CL_CPERM[k / rows] + 32 * (k % rows);
            w[s * K + k] = i < nul ? 2 : d[i - nul];
        }
    }
    for (int k = 0, j = 0; k < E; j = (j + 1) % (3 * K)) {
        if (w[j] != 2) {
            out[k++] = w[j];
        }
    }
}
/* Turbo code and rate matching (TS 36.212 5.1.3.2, 5.1.4.1); in has no filler. */
static void turbo(const uint8_t *in, int K, int rv, uint8_t *out, int E)
{
    static uint8_t d[3][6200], w[3 * 6300];
    int f1 = 0, f2 = 0;
    for (int i = 0; i < 188; i++) {
        if (CL_CB[i] == K) {
            f1 = CL_F1[i];
            f2 = CL_F2[i];
        }
    }
    uint8_t tail[2][6];
    for (int e = 0; e < 2; e++) {
        int a = 0, b = 0, c = 0;
        for (int i = 0; i < K; i++) {
            const int u = e ? in[((long)f1 * i + (long)f2 * i % K * i) % K] : in[i];
            const int r = u ^ b ^ c, z = r ^ a ^ c;
            c = b;
            b = a;
            a = r;
            if (!e) {
                d[0][i] = u;
            }
            d[1 + e][i] = z;
        }
        for (int i = 0; i < 3; i++) {
            tail[e][2 * i] = b ^ c;
            tail[e][2 * i + 1] = a ^ c;
            c = b;
            b = a;
            a = 0;
        }
    }
    static const uint8_t T[3][4][2] = {
        {{0, 0}, {0, 3}, {1, 0}, {1, 3}}, {{0, 1}, {0, 4}, {1, 1}, {1, 4}}, {{0, 2}, {0, 5}, {1, 2}, {1, 5}}};
    for (int s = 0; s < 3; s++) {
        for (int i = 0; i < 4; i++) {
            d[s][K + i] = tail[T[s][i][0]][T[s][i][1]];
        }
    }
    const int D = K + 4, R = (D + 31) / 32, Kp = 32 * R, nul = Kp - D, Nc = 3 * Kp;
    for (int k = 0; k < Kp; k++) {
        const int i = CL_TPERM[k / R] + 32 * (k % R), j = (i + 1) % Kp;
        w[k] = i < nul ? 2 : d[0][i - nul];
        w[Kp + 2 * k] = i < nul ? 2 : d[1][i - nul];
        w[Kp + 2 * k + 1] = j < nul ? 2 : d[2][j - nul];
    }
    int j = R * (2 * ((Nc + 8 * R - 1) / (8 * R)) * rv + 2);
    for (int k = 0; k < E; j++) {
        if (w[j % Nc] != 2) {
            out[k++] = w[j % Nc];
        }
    }
}

typedef struct {
    int l, k; /* the lowest subcarrier of its group */
} reg_t;

static void lte_control(const air_cell_t *c, int sf, int cfi, const uint8_t *dci, int len)
{
    static reg_t reg[800];
    static bool used[800];
    static cx x[640];
    static int re[640];
    int regs = 0, first[200], n0 = 0;
    const int nrb = c->nrb, ports = c->ports < 2 ? 2 : c->ports;
    /* Numbered by subcarrier first, then symbol (TS 36.211 6.8.5). */
    for (int k = 0; k < 12 * nrb; k++) {
        for (int l = 0; l < 3; l++) {
            if (k % (l == 0 || (l == 1 && c->ports == 4) ? 6 : 4) == 0) {
                used[regs] = false;
                reg[regs++] = (reg_t){l, k};
            }
        }
    }
    uint8_t b[640];
    static const uint8_t CFI[3][3] = {{0, 1, 1}, {1, 0, 1}, {1, 1, 0}};
    for (int i = 0; i < 32; i++) {
        b[i] = CFI[cfi - 1][i % 3];
    }
    modulate(b, 32, (uint32_t)(sf + 1) * (2 * c->pci + 1) * 512 + c->pci, x);
#define REG_RES(r, at)                                                         \
    for (int k_ = reg[r].k, o_ = 0; o_ < 4; k_++) {                            \
        if (!crs_at(reg[r].l == 0 ? ports : c->ports, reg[r].l, k_, c->pci)) { \
            re[(at) + o_++] = reg[r].l * 1200 + k_;                            \
        }                                                                      \
    }
    for (int i = 0; i < 4; i++) {
        const int k = (6 * (c->pci % (2 * nrb)) + i * nrb / 2 * 6) % (12 * nrb);
        for (int r = 0; r < regs; r++) {
            if (reg[r].l == 0 && reg[r].k == k) {
                used[r] = true;
                REG_RES(r, 4 * i)
            }
        }
    }
    map_div(c->ports, x, re, 16);
    if (!len) {
        return;
    }
    /* PHICH groups, Ng = 1, stay empty. */
    for (int r = 0; r < regs; r++) {
        if (reg[r].l == 0 && !used[r]) {
            first[n0++] = r;
        }
    }
    for (int m = 0; m < (nrb + 7) / 8; m++) {
        for (int i = 0; i < 3; i++) {
            used[first[(c->pci + m + i * n0 / 3) % n0]] = true;
        }
    }
    static int list[800], order[800];
    int M = 0;
    for (int r = 0; r < regs; r++) {
        if (!used[r] && reg[r].l < cfi) {
            list[M++] = r;
        }
    }
    /* The interleaver (6.8.5): quadruplet order[i] goes to the i-th group,
     * after a cyclic shift. */
    const int rows = (M + 31) / 32, nul = 32 * rows - M;
    int n = 0;
    for (int col = 0; col < 32; col++) {
        for (int r = 0; r < rows; r++) {
            const int i = 32 * r + CL_CPERM[col] - nul;
            if (i >= 0) {
                order[n++] = i;
            }
        }
    }
    static int where[800];
    for (int i = 0; i < M; i++) {
        where[order[(i + c->pci) % M]] = list[i];
    }
    uint8_t m[64];
    memcpy(m, dci, (size_t)len);
    crc_add(m, len, 0x1021, 16, 0, 0xffff);
    static uint8_t e[40000];
    memset(e, 0, sizeof e);
    conv(m, len + 16, e, 4 * 72); /* four elements, the search space's second place */
    memmove(e + 4 * 72, e, 4 * 72);
    memset(e, 0, 4 * 72);
    modulate(e, 8 * 72, (uint32_t)sf * 512 + c->pci, x);
    for (int i = 0; i < 36; i++) {
        REG_RES(where[36 + i], 4 * i)
    }
    map_div(c->ports, x + 144, re, 144);
}

static int riv(int n, int s, int L)
{
    return L - 1 <= n / 2 ? n * (L - 1) + s : n * (n - L + 1) + n - 1 - s;
}
static int width(int n)
{
    return (int)ceil(log2(n * (n + 1) / 2));
}

static void lte_message(const air_cell_t *c, int sf, const air_msg_t *m, int rv, int turn)
{
    uint8_t dci[40] = {0}, tb[2400] = {0};
    int len, tbs = 0, L, s, cfi = 2;
    if (m->compact) {
        /* TS 36.212 5.3.3.1.4, for 25 blocks: spread over the first 24, where
         * the two halves of TS 36.211 6.2.3.2 cover the same ones. */
        int i = 0;
        while (CL_T1C[i] < m->n) {
            i++;
        }
        tbs = CL_T1C[i];
        const int v = riv(12, 0, 12);
        for (len = 0; len < 7; len++) {
            dci[len] = v >> (6 - len) & 1;
        }
        for (; len < 12; len++) {
            dci[len] = i >> (11 - len) & 1;
        }
        rv = (3 * (turn % 4) + 1) / 2 % 4;
        s = 0;
        L = 24;
    } else {
        int i = 0;
        while (CL_TBS3[2 * i + 1] < m->n) {
            i++;
        }
        tbs = CL_TBS3[2 * i + 1];
        L = tbs > 600 ? 12 : 6;
        s = 3;
        const int bits = width(c->nrb), v = riv(c->nrb, s, L);
        dci[0] = 1;
        for (int b = 0; b < bits; b++) {
            dci[2 + b] = v >> (bits - 1 - b) & 1;
        }
        for (int b = 0; b < 5; b++) {
            dci[2 + bits + b] = i >> (4 - b) & 1;
        }
        dci[2 + bits + 9] = rv >> 1;
        dci[2 + bits + 10] = rv & 1;
        dci[2 + bits + 12] = 1; /* N_PRB = 3 */
        len = 15 + bits;
        len += len == 24 || len == 26;
    }
    lte_control(c, sf, cfi, dci, len);
    memcpy(tb, m->bits, (size_t)m->n);
    crc_add(tb, tbs, 0x864CFB, 24, 0, 0);
    static int re[20000];
    static uint8_t e[40000];
    static cx x[20000];
    int n = 0;
    const int nrb = c->nrb, mid = 6 * nrb;
    for (int l = cfi; l < 14; l++) {
        for (int k = 0; k < 12 * nrb; k++) {
            const int rb = k / 12;
            if (rb < s || rb >= s + L) {
                continue;
            }
            if (crs_at(c->ports, l, k, c->pci)) {
                continue;
            }
            const bool sync = (sf == 0 || sf == 5) && (l == 5 || l == 6), pbch = sf == 0 && l >= 7 && l < 11;
            if ((sync || pbch) && k >= mid - 36 && k < mid + 36) {
                continue;
            }
            re[n++] = l * 1200 + k;
        }
    }
    int K = 0;
    while (CL_CB[K] < tbs + 24) {
        K++;
    }
    static uint8_t cb[6200];
    const int F = CL_CB[K] - tbs - 24;
    memset(cb, 0, (size_t)F);
    memcpy(cb + F, tb, (size_t)tbs + 24);
    turbo(cb, CL_CB[K], rv, e, 2 * n);
    modulate(e, 2 * n, (0xffffu << 14) + (uint32_t)sf * 512 + c->pci, x);
    map_div(c->ports, x, re, n);
}

static void lte_sync(const air_cell_t *c, int sf)
{
    static const int U[3] = {25, 29, 34};
    const int n2 = c->pci % 3, n1 = c->pci / 3, k0 = 6 * c->nrb - 31;
    uint8_t s[31] = {0, 0, 0, 0, 1}, ch[31] = {0, 0, 0, 0, 1}, z[31] = {0, 0, 0, 0, 1};
    for (int i = 0; i < 26; i++) {
        s[i + 5] = s[i + 2] ^ s[i];
        ch[i + 5] = ch[i + 3] ^ ch[i];
        z[i + 5] = z[i + 4] ^ z[i + 2] ^ z[i + 1] ^ z[i];
    }
    const int qp = n1 / 30, q = (n1 + qp * (qp + 1) / 2) / 30, mp = n1 + q * (q + 1) / 2, m0 = mp % 31,
              m1 = (m0 + mp / 31 + 1) % 31, a = sf ? m1 : m0, b = sf ? m0 : m1;
    for (int n = 0; n < 62; n++) {
        const int h = n / 2;
        const int bit = n % 2 ? s[(h + b) % 31] ^ ch[(h + n2 + 3) % 31] ^ z[(h + a % 8) % 31]
                              : s[(h + a) % 31] ^ ch[(h + n2) % 31];
        s_g.a[0][5][k0 + n] = bit ? -1 : 1;
        s_g.a[0][6][k0 + n] =
            cexpf(-I * (float)(PI * U[n2] * (n < 31 ? n * (n + 1) : (n + 1) * (n + 2)) / 63.0));
    }
}
static void lte_pbch(const air_cell_t *c, int sfn)
{
    static const uint8_t W[101] = {[6] = 0, [15] = 1, [25] = 2, [50] = 3, [75] = 4, [100] = 5};
    static uint8_t e[40000];
    static cx x[20000];
    int re[240], n = 0;
    uint8_t m[40] = {0};
    for (int i = 0; i < 3; i++) {
        m[i] = W[c->nrb] >> (2 - i) & 1;
    }
    m[4] = 1; /* PHICH: normal, one */
    for (int i = 0; i < 8; i++) {
        m[6 + i] = sfn >> (9 - i) & 1;
    }
    crc_add(m, 24, 0x1021, 16, 0, c->ports == 4 ? 0x5555 : c->ports == 2 ? 0xffff : 0);
    conv(m, 40, e, 1920);
    modulate(e, 1920, (uint32_t)c->pci, x);
    for (int l = 7; l < 11; l++) {
        for (int k = 0; k < 72; k++) {
            const int at = 6 * c->nrb - 36 + k;
            if (!crs_at(4, l, at, c->pci)) {
                re[n++] = l * 1200 + at;
            }
        }
    }
    map_div(c->ports, x + 240 * (sfn % 4), re, 240);
}
static void lte_subframe(const air_cell_t *c, int sfn, int sf)
{
    memset(&s_g, 0, sizeof s_g);
    s_g.nrb = c->nrb;
    uint8_t g[440];
    for (int p = 0; p < c->ports; p++) {
        for (int l = 0; l < 14; l++) {
            const int v = crs_k(p, l, c->pci);
            if (v < 0) {
                continue;
            }
            gold(1024u * (7 * (2 * sf + l / 7 + 1) + l % 7 + 1) * (2 * c->pci + 1) + 2 * c->pci + 1, g, 440);
            for (int i = 0; i < 2 * c->nrb; i++) {
                s_g.a[p][l][6 * i + v] = qpsk(g + 2 * (i + 110 - c->nrb));
            }
        }
    }
    if (sf == 0 || sf == 5) {
        lte_sync(c, sf);
    }
    if (sf == 0) {
        lte_pbch(c, sfn);
    }
    if (sf == 5 && sfn % 2 == 0 && c->msgs) {
        static const int RV[4] = {0, 2, 3, 1};
        lte_message(c, 5, &c->msg[0], RV[sfn / 2 % 4], sfn / 2);
        return;
    }
    for (int i = 1; i < c->msgs; i++) {
        const air_msg_t *m = &c->msg[i];
        const int at = (sfn % m->period) * 10 + sf;
        if (at == m->first) {
            lte_message(c, sf, m, 0, m->first % 10);
            return;
        }
    }
    lte_control(c, sf, 1, NULL, 0);
}

/* ---- 5G ---- */

/* 0 to 575: 48 blocks around CORESET 0's centre; the block at its own. */
static cx s_nr[14][576], s_ssb[4][240];
static bool s_ssb_on;

/* Polar code to 864 bits (TS 38.212 5.3.1, 5.4.1), K with its CRC. */
static void polar(const uint8_t *in, int K, int E, uint8_t *out)
{
    enum {
        N = 512
    };
    uint8_t c[164], u[N] = {0};
    int n = 0, info[164], left = K;
    for (int i = 0; i < 164; i++) {
        if (CL_POLIL[i] >= 164 - K) {
            c[n++] = in[CL_POLIL[i] - (164 - K)];
        }
    }
    for (int i = 1023; i >= 0 && left; i--) {
        if (CL_POLQ[i] < N) {
            info[--left] = CL_POLQ[i];
        }
    }
    for (int i = 0; i < K; i++) {
        for (int j = i + 1; j < K; j++) {
            if (info[j] < info[i]) {
                const int t = info[i];
                info[i] = info[j];
                info[j] = t;
            }
        }
        u[info[i]] = c[i];
    }
    for (int s = 1; s < N; s *= 2) {
        for (int i = 0; i < N; i++) {
            if (!(i & s)) {
                u[i] ^= u[i + s];
            }
        }
    }
    for (int i = 0; i < E; i++) {
        const int k = i % N;
        out[i] = u[CL_POLSB[32 * k / N] * (N / 32) + k % (N / 32)];
    }
}
/* LDPC base graph 2 (5.3.2, 5.4.2); in has A + 16 bits. */
static void ldpc(const uint8_t *in, int B, int rv, uint8_t *out, int E)
{
    const int kb = B > 640 ? 10 : B > 560 ? 9 : B > 192 ? 8 : 6;
    int Z = 1000, set = 0;
    for (int a = 2; a < 16; a += a == 2 ? 1 : 2) {
        for (int z = a; z <= 384; z *= 2) {
            if (kb * z >= B && z < Z) {
                Z = z;
                set = a == 2 ? 0 : a / 2;
            }
        }
    }
    const uint16_t *T = CL_BG2 + set * 42 * 52;
    static uint8_t x[52 * 384];
    memset(x, 0, sizeof x);
    memcpy(x, in, (size_t)B);
#define SH(r, c, z) (((z) + T[(r) * 52 + (c)]) % Z)
#define ROW(r, upto, z)                         \
    ({                                          \
        int s_ = 0;                             \
        for (int c_ = 0; c_ < (upto); c_++) {   \
            if (T[(r) * 52 + c_] != 65535) {    \
                s_ ^= x[c_ * Z + SH(r, c_, z)]; \
            }                                   \
        }                                       \
        s_;                                     \
    })
    /* The four core checks: summed, only the first parity block is left. */
    int shift = -1;
    uint8_t sum[384] = {0};
    for (int r = 0; r < 4; r++) {
        for (int z = 0; z < Z; z++) {
            sum[z] ^= ROW(r, 10, z);
        }
    }
    int count[384] = {0};
    for (int r = 0; r < 4; r++) {
        if (T[r * 52 + 10] != 65535) {
            count[T[r * 52 + 10] % Z] ^= 1;
        }
    }
    for (int z = 0; z < Z; z++) {
        shift = count[z] ? z : shift;
    }
    for (int z = 0; z < Z; z++) {
        x[10 * Z + (z + shift) % Z] = sum[z];
    }
    /* Then each row has one unknown block. */
    bool known[4] = {true, false, false, false};
    for (int left = 3; left;) {
        for (int r = 0; r < 4; r++) {
            int un = 0, at = 0;
            for (int c = 1; c < 4; c++) {
                if (T[r * 52 + 10 + c] != 65535 && !known[c]) {
                    un++;
                    at = c;
                }
            }
            if (un == 1) {
                for (int z = 0; z < Z; z++) {
                    const int v = ROW(r, 14, z);
                    x[(10 + at) * Z + SH(r, 10 + at, z)] = v;
                }
                known[at] = true;
                left--;
            }
        }
    }
    for (int r = 4; r < 42; r++) {
        for (int z = 0; z < Z; z++) {
            x[(10 + r) * Z + SH(r, 10 + r, z)] = ROW(r, 10 + r, z);
        }
    }
    static const int K0[4] = {0, 13, 25, 43};
    for (int k = 0, j = K0[rv] * Z; k < E; j = (j + 1) % (50 * Z)) {
        if (j + 2 * Z >= B && j + 2 * Z < 10 * Z) {
            continue; /* filler */
        }
        out[k++] = x[2 * Z + j];
    }
}
static cx pilot(const uint8_t *g, int i)
{
    return qpsk(g + 2 * i);
}
static uint32_t dmrs_init(int slot, int l, int id)
{
    return (uint32_t)((131072ull * (14 * slot + l + 1) * (2 * id + 1) + 2 * id) & 0x7fffffff);
}

static void nr_ssb(const air_cell_t *c, int sfn)
{
    uint8_t x[127] = {0, 1, 1, 0, 1, 1, 1}, x0[127] = {1}, x1[127] = {1};
    const int n2 = c->pci % 3, n1 = c->pci / 3, m0 = 15 * (n1 / 112) + 5 * n2, m1 = n1 % 112, v = c->pci % 4;
    for (int i = 0; i < 120; i++) {
        x[i + 7] = x[i + 4] ^ x[i];
        x0[i + 7] = x0[i + 4] ^ x0[i];
        x1[i + 7] = x1[i + 1] ^ x1[i];
    }
    memset(s_ssb, 0, sizeof s_ssb);
    for (int n = 0; n < 127; n++) {
        s_ssb[0][56 + n] = 1 - 2 * x[(n + 43 * n2) % 127];
        s_ssb[2][56 + n] = (1 - 2 * x0[(n + m0) % 127]) * (1 - 2 * x1[(n + m1) % 127]);
    }
    /* MIB (TS 38.331), then the bits the PBCH adds: frame, half, k_SSB (TS 38.212 7.1.1). */
    uint8_t m[24] = {0}, a[56] = {0}, g[2000];
    int n = 1;
#define PUT(v_, w_)                  \
    for (int b_ = (w_); b_--; n++) { \
        m[n] = (v_) >> b_ & 1;       \
    }
    PUT(sfn >> 4, 6)
    PUT(0, 1)
    PUT(c->kssb & 15, 4)
    PUT(1, 1) /* the PDSCH's pilots start at symbol 3 */
    PUT(c->coreset, 4)
    PUT(c->search, 4)
    PUT(1, 1) /* not barred */
    PUT(1, 1)
    int js = 0, jo = 14;
    for (int i = 0; i < 24; i++) {
        a[CL_POLG[i >= 1 && i <= 6 ? js++ : jo++]] = m[i];
    }
    for (int i = 0; i < 4; i++) {
        a[CL_POLG[js++]] = sfn >> (3 - i) & 1;
    }
    a[CL_POLG[10]] = 0;
    a[CL_POLG[11]] = c->kssb >> 4 & 1;
    gold((uint32_t)c->pci, g, 2000);
    for (int i = 0, j = 29 * (2 * a[CL_POLG[7]] + a[CL_POLG[8]]); i < 32; i++) {
        if (i != CL_POLG[7] && i != CL_POLG[8] && i != CL_POLG[10]) {
            a[i] ^= g[j++];
        }
    }
    crc_add(a, 32, 0xB2B117, 24, 0, 0);
    uint8_t e[864];
    polar(a, 56, 864, e);
    for (int i = 0; i < 864; i++) {
        e[i] ^= g[i];
    }
    uint8_t d[288];
    gold(2048u * (c->pci / 4 + 1) + 64 + c->pci % 4, d, 288);
    int p = 0;
    n = 0;
    for (int l = 1; l < 4; l++) {
        for (int k = 0; k < 240; k++) {
            if (l == 2 && k >= 48 && k < 192) {
                continue;
            }
            s_ssb[l][k] = k % 4 == v ? pilot(d, p++) : qpsk(e + 2 * n++);
        }
    }
}

/* CORESET 0's 48 blocks in one symbol, all eight of its elements; the
 * message over blocks 4 to 43, up to the slot's end. */
static void nr_message(const air_cell_t *c, int slot, const air_msg_t *m, bool si, int rv)
{
    enum {
        RB = 4,
        L = 40
    };
    const int S = si ? 2 : 3, NL = 14 - S; /* the default list's first, and SIB1's own */
    uint8_t d[64] = {0}, tb[2400] = {0}, g[4000];
    static uint8_t e[40000];
    static cx x[20000];
    const int offset = c->coreset == 6 ? 12 : 16;
    /* QPSK, MCS by size (TS 38.214 5.1.3.2). */
    static const int DM[3] = {3, 7, 11};
    int mcs = 0, tbs = 0;
    for (; mcs < 10; mcs++) {
        const double ni = (12 * NL - 36 < 156 ? 12 * NL - 36 : 156) * L * (CL_NMCS[mcs] / 1024.0) * 2;
        const int q = (int)fmax(3, floor(log2(ni)) - 6),
                  want = (int)fmax(24, (1 << q) * floor(ni / (1 << q)));
        for (int i = 0; i < 93; i++) {
            tbs = CL_NTBS[i];
            if (tbs >= want) {
                break;
            }
        }
        if (tbs >= m->n) {
            break;
        }
    }
    int n = 0;
#define BITS(v_, w_)                 \
    for (int b_ = (w_); b_--; n++) { \
        d[n] = (v_) >> b_ & 1;       \
    }
    BITS(riv(48, RB, L), 11)
    BITS(0, 4) /* the list's first entry */
    BITS(0, 1)
    BITS(mcs, 5)
    BITS(rv, 2)
    BITS(si, 1)
    uint8_t t[90];
    memset(t, 1, 24);
    memset(t + 24, 0, sizeof t - 24);
    memcpy(t + 24, d, 39);
    crc_add(t, 63, 0xB2B117, 24, 0, 0xffff);
    polar(t + 24, 63, 864, e);
    gold((uint32_t)c->pci, g, 864);
    for (int i = 0; i < 864; i++) {
        e[i] ^= g[i];
    }
    gold(dmrs_init(slot, 0, c->pci), g, 576);
    /* Control element j lies on the six blocks of group (j / 2 + 4 (j % 2) + pci) mod 8
     * (TS 38.211 7.3.2.2, interleaved by two); the symbols go up in frequency. */
    n = 0;
    for (int k = 0; k < 576; k++) {
        s_nr[0][k] = k % 4 == 1 ? pilot(g, k / 4) : qpsk(e + 2 * n++);
    }
    /* The message. */
    memcpy(tb, m->bits, (size_t)m->n);
    crc_add(tb, tbs, 0x1021, 16, 0, 0);
    const int E = 24 * L * (NL - 3);
    static uint8_t f[40000];
    ldpc(tb, tbs + 16, rv, f, E);
    for (int i = 0; i < E / 2; i++) { /* TS 38.212 5.4.2.2 */
        e[2 * i] = f[i];
        e[2 * i + 1] = f[E / 2 + i];
    }
    modulate(e, E, (0xffffu << 15) + (uint32_t)c->pci, x);
    n = 0;
    for (int l = S; l < S + NL; l++) {
        const bool dm = l == DM[0] || l == DM[1] || l == DM[2];
        if (dm) {
            gold(dmrs_init(slot, l, c->pci), g, 4000);
        }
        for (int k = 12 * RB; k < 12 * (RB + L); k++) {
            if (dm) {
                s_nr[l][k] = k % 2 ? 0 : pilot(g, k / 2 + (si ? 6 * (c->point_a - offset) : 0));
            } else {
                s_nr[l][k] = x[n++];
            }
        }
    }
}
static void nr_slot(const air_cell_t *c, int sfn, int slot)
{
    memset(s_nr, 0, sizeof s_nr);
    s_ssb_on = slot == 0 && sfn % 2 == 0;
    if (s_ssb_on) {
        nr_ssb(c, sfn);
    }
    static const int RV[4] = {0, 2, 3, 1};
    for (int i = 0; i < c->msgs; i++) {
        const air_msg_t *m = &c->msg[i];
        if ((sfn % m->period) * 10 + slot == m->first) {
            nr_message(c, slot, m, i > 0, i ? 0 : RV[sfn / 2 % 4]);
        }
    }
}

/* ---- the air ---- */

/* One symbol's subcarriers, the first at `f` Hz from the tuned centre, over
 * samples i0..i1 of the burst. ref: when its useful part starts, t0's way. */
static void symbol(const cx *a, int m, double f, double phase, float gain, double ref, double rate, int i0,
    int i1, float *iq, int skip)
{
    for (int k = 0; k < m; k++) {
        if (a[k] == 0) {
            continue;
        }
        const double w = 2 * PI * (f + 15e3 * (k + (skip && k >= skip))), at = i0 / rate - ref;
        cx p = a[k] * gain * (cx)cexp(I * (fmod(w * at, 2 * PI) + phase));
        const cx st = (cx)cexp(I * w / rate);
        for (int i = i0; i < i1; i++) {
            iq[2 * i] += crealf(p);
            iq[2 * i + 1] += cimagf(p);
            p *= st;
        }
    }
}

void air_add(const air_cell_t *c, float *iq, int n, int msps, double hz, double t, double fast)
{
    /* In the cell's time: the receiver's second is shorter, its tuning higher. */
    const double rate = msps * 1e6 * (1 + fast), lo = hz * (1 + fast), first = t / (1 + fast) - c->t0;
    const long s0 = (long)floor(first / 1e-3) - 1, s1 = (long)floor((first + n / rate) / 1e-3) + 1;
    static float h[4][2] = {{1, 0}, {0.6f, 0.7f}, {-0.8f, 0.4f}, {0.3f, -0.9f}};
    for (long s = s0 < 0 ? 0 : s0; s <= s1; s++) {
        const int sfn = (int)(s / 10 % 1024), sub = (int)(s % 10);
        if (c->nr) {
            nr_slot(c, sfn, sub);
        } else {
            lte_subframe(c, sfn, sub);
        }
        for (int l = 0; l < 14; l++) {
            const double useful = s * 1e-3 + (160 + 2192 * l + (l >= 7 ? 16 : 0)) * TS;
            const double from = useful - (l % 7 ? 144 : 160) * TS, ref = useful - first;
            int i0 = (int)ceil((from - first) * rate), i1 = (int)ceil((useful + 2048 * TS - first) * rate);
            i0 = i0 < 0 ? 0 : i0;
            i1 = i1 > n ? n : i1;
            if (i0 >= i1) {
                continue;
            }
            if (!c->nr) {
                /* The carrier runs on; each symbol starts its subcarriers anew. */
                const double ph = 2 * PI * fmod((c->hz - lo) * (useful - first), 1);
                for (int p = 0; p < c->ports; p++) {
                    static cx a[1200];
                    for (int k = 0; k < 12 * c->nrb; k++) {
                        a[k] = s_g.a[p][l][k] * (h[p][0] + I * h[p][1]);
                    }
                    symbol(a, 12 * c->nrb, c->hz - lo - 15e3 * 6 * c->nrb, ph, c->gain, ref, rate, i0, i1, iq,
                        6 * c->nrb);
                }
                continue;
            }
            /* TS 38.211 5.4: the carrier too starts anew at each symbol. */
            const double ph = -2 * PI * fmod(lo * useful, 1);
            const double set = c->hz - 1.8e6 - 15e3 * c->kssb - 180e3 * (c->coreset == 6 ? 12 : 16);
            symbol(s_nr[l], 576, set - lo, ph, c->gain, ref, rate, i0, i1, iq, 0);
            if (s_ssb_on && l >= 2 && l < 6) {
                symbol(s_ssb[l - 2], 240, c->hz - 1.8e6 - lo, ph, c->gain, ref, rate, i0, i1, iq, 0);
            }
        }
    }
}
