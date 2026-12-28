/* The four channel codes the cells use (cl_code.h). */
#include <math.h>
#include <string.h>

#include "cl_code.h"
#include "cl_dsp.h"
#include "cl_tables.h"

static int low_zeros(int v)
{
    int n = 0;
    while (!(v >> n & 1)) {
        n++;
    }
    return n;
}
static int parity(int v)
{
    int p = 0;
    for (; v; v &= v - 1) {
        p ^= 1;
    }
    return p;
}
/* ---- polar code, N 512, successive cancellation with a list of 8 (CL_TS 38.212 5.3.1, 5.4.1) ---- */
#define LST 8
typedef struct {
    float l[512];
    uint8_t c[512];
    uint8_t u[72];
    float pm;
} path_t; /* node of size 2^s at offset 2^s */
static path_t s_paths[LST];
/* The next bit's likelihood: down the tree from the node phase ph turns at. */
static void polar_llr(path_t *q, const float *ch, int ph)
{
    int s = ph ? low_zeros(ph) : 9;
    if (ph) {
        const float *up = s == 8 ? ch : q->l + (2 << s);
        const int h = 1 << s;
        float *o = q->l + h;
        const uint8_t *c = q->c + h;
        for (int i = 0; i < h; i++) {
            o[i] = up[i + h] + (c[i] ? -up[i] : up[i]);
        }
    }
    for (s = s - 1; s >= 0; s--) {
        const float *up = s == 8 ? ch : q->l + (2 << s);
        const int h = 1 << s;
        float *o = q->l + h;
        for (int i = 0; i < h; i++) {
            const float a = up[i];
            const float b = up[i + h];
            const float x = fabsf(a);
            const float y = fabsf(b);
            const float m = x < y ? x : y;
            o[i] = (a < 0) != (b < 0) ? -m : m;
        }
    }
}
/* The places of v's n values from the smallest up. */
static void order(const float *v, int n, int *o)
{
    for (int i = 0; i < n; i++) {
        int j = i;
        while (j && v[o[j - 1]] > v[i]) {
            o[j] = o[j - 1];
            j--;
        }
        o[j] = i;
    }
}
/* Information bit ni both ways in each of np paths, the best LST kept. dec: the
 * bit each took. Returns how many there are now. */
static int polar_fork(path_t *P, int np, int ni, uint8_t *dec)
{
    float c[2 * LST];
    int o[2 * LST];
    const int m = 2 * np;
    for (int p = 0; p < np; p++) {
        const float a = P[p].l[1];
        c[p] = P[p].pm + (a < 0 ? -a : 0);
        c[p + np] = P[p].pm + (a > 0 ? a : 0);
    }
    order(c, m, o);
    const int keep = m < LST ? m : LST;
    int8_t own[LST];
    memset(own, -1, sizeof own);
    int todo[LST];
    int nt = 0;
    for (int i = 0; i < keep; i++) {
        const int p = o[i] % np;
        if (own[p] < 0) {
            own[p] = i;
        } else {
            todo[nt++] = i;
        }
    }
    int fr = 0;
    for (int i = 0; i < nt; i++) {
        while (fr < np && own[fr] >= 0) {
            fr++;
        }
        const int src = o[todo[i]] % np;
        memcpy(&P[fr], &P[src], sizeof(path_t));
        own[fr] = todo[i];
        fr++;
    }
    for (int p = 0; p < keep; p++) {
        const int i = own[p];
        dec[p] = o[i] >= m / 2;
        P[p].pm = c[o[i]];
        P[p].u[ni] = dec[p];
    }
    return keep;
}
/* Phase ph's bit, back up the tree. */
static void polar_bit(path_t *q, int ph, uint8_t bit)
{
    uint8_t cur[512];
    cur[0] = bit;
    int s = 0;
    uint8_t *c = q->c;
    while ((ph >> s) & 1) {
        const int h = 1 << s;
        memcpy(cur + h, cur, h);
        for (int i = 0; i < h; i++) {
            cur[i] = c[h + i] ^ cur[h + i];
        }
        s++;
    }
    if (s < 9) {
        memcpy(c + (1 << s), cur, 1 << s);
    }
}

static int polar_dec(const float *ch, const uint8_t *info, int K, uint8_t (*res)[72])
{
    path_t *P = s_paths;
    int np = 1;
    int ni = 0;
    P[0].pm = 0;
    for (int ph = 0; ph < 512; ph++) {
        for (int p = 0; p < np; p++) {
            polar_llr(&P[p], ch, ph);
        }
        uint8_t dec[LST] = {0};
        if (info[ph]) {
            np = polar_fork(P, np, ni++, dec);
        } else {
            for (int p = 0; p < np; p++) {
                const float a = P[p].l[1];
                if (a < 0) {
                    P[p].pm -= a;
                }
            }
        }
        for (int p = 0; p < np; p++) {
            polar_bit(&P[p], ph, dec[p]);
        }
    }
    float pm[LST];
    int o[LST];
    for (int i = 0; i < np; i++) {
        pm[i] = P[i].pm;
    }
    order(pm, np, o);
    for (int i = 0; i < np; i++) {
        memcpy(res[i], P[o[i]].u, K);
    }
    return np;
}
bool cl_polar_msg(const float *e, int E, int K, bool dci_crc, uint8_t *out)
{
    enum {
        N = 512
    };
    static float y[N];
    static float d[N];
    static uint8_t info[N];
    static uint8_t res[LST][72];
    static uint16_t J[N];
    uint8_t pi[72];
    int np = 0;
    for (int n = 0; n < N; n++) {
        J[n] = CL_POLSB[32 * n / N] * (N / 32) + n % (N / 32);
    }
    memset(y, 0, sizeof y);
    if (E >= N) {
        for (int i = 0; i < E; i++) {
            y[i % N] += e[i];
        }
    } else {
        memcpy(y + N - E, e, E * 4);
    }
    memset(info, 2, N);
    if (E < N) {
        for (int n = 0; n < N - E; n++) {
            info[J[n]] = 0;
        }
        const int t = E * 4 >= 3 * N ? (3 * N - 2 * E + 3) / 4 : (9 * N - 4 * E + 15) / 16;
        for (int n = 0; n < t; n++) {
            info[n] = 0;
        }
    }
    int left = K;
    for (int i = 1023; i >= 0 && left; i--) {
        const int q = CL_POLQ[i];
        if (q < N && info[q] == 2) {
            info[q] = 1;
            left--;
        }
    }
    for (int n = 0; n < N; n++) {
        if (info[n] == 2) {
            info[n] = 0;
        }
        d[J[n]] = y[n];
    }
    for (int i = 0; i < 164; i++) {
        if (CL_POLIL[i] >= 164 - K) {
            pi[np++] = CL_POLIL[i] - (164 - K);
        }
    }
    const int n = polar_dec(d, info, K, res);
    for (int p = 0; p < n; p++) {
        uint8_t c[72];
        int any = 0;
        for (int i = 0; i < K; i++) {
            c[pi[i]] = res[p][i];
            any |= res[p][i];
        }
        uint8_t one[24];
        memset(one, 1, 24);
        const uint32_t r = dci_crc
                               ? cl_crc(c, K - 24, 0xB2B117, 24, cl_crc(one, 24, 0xB2B117, 24, 0)) ^ 0xffff
                               : cl_crc(c, K - 24, 0xB2B117, 24, 0);
        if (any && r == cl_bits(c + K - 24, 24)) {
            memcpy(out, c, K - 24);
            return true;
        }
    }
    return false;
}
/* ---- LDPC, base graph 2 (CL_TS 38.212 5.3.2), layered normalised min-sum ---- */
/* One row of the base graph: its n blocks at c[], turned by s[]. m: what the
 * row said of each bit the last time. */
static void ldpc_row(float *L, float *m, const int *c, const int *s, int n, int Z)
{
    for (int z = 0; z < Z; z++) {
        float q[12];
        float m1 = 1e9f;
        float m2 = 1e9f;
        int at = 0;
        int sg = 0;
        float *p[12];
        for (int j = 0; j < n; j++) {
            int i = z + s[j];
            if (i >= Z) {
                i -= Z;
            }
            p[j] = &L[c[j] + i];
            q[j] = *p[j] - m[j * Z + z];
            const float v = fabsf(q[j]);
            sg ^= q[j] < 0;
            if (v < m1) {
                m2 = m1;
                m1 = v;
                at = j;
            } else if (v < m2) {
                m2 = v;
            }
        }
        m1 *= .75f;
        m2 *= .75f;
        for (int j = 0; j < n; j++) {
            const float v = j == at ? m2 : m1;
            const float w = (sg ^ (q[j] < 0)) ? -v : v;
            m[j * Z + z] = w;
            *p[j] = q[j] + w;
        }
    }
}

int cl_ldpc(const float *y, int ny, int B, int A, int Z, uint8_t *out)
{
    static float L[52 * 384];
    static float M[200 * 384];
    static const uint8_t odd[8] = {1, 3, 5, 7, 9, 11, 13, 15};
    int a = Z;
    while (!(a & 1)) {
        a >>= 1;
    }
    int ls = 0;
    while (odd[ls] != a && !(a == 1 && ls == 0)) {
        ls++;
    }
    const uint16_t *T = CL_BG2 + ls * 42 * 52;
    memset(L, 0, 2 * Z * 4);
    memcpy(L + 2 * Z, y, ny * 4);
    memset(L + 2 * Z + ny, 0, (50 * Z - ny) * 4);
    for (int i = B; i < 10 * Z; i++) {
        L[i] = 1e3f;
    }
    memset(M, 0, 200 * Z * 4);
    for (int it = 1; it <= 40; it++) {
        float *m = M;
        for (int r = 0; r < 42; r++) {
            int c[12];
            int s[12];
            int n = 0;
            for (int j = 0; j < 52; j++) {
                if (T[r * 52 + j] != 65535) {
                    c[n] = j * Z;
                    s[n++] = T[r * 52 + j] % Z;
                }
            }
            ldpc_row(L, m, c, s, n, Z);
            m += n * Z;
        }
        int any = 0;
        for (int i = 0; i < B; i++) {
            out[i] = L[i] < 0;
            any |= out[i];
        }
        if (any && cl_crc(out, A, 0x1021, 16, 0) == cl_bits(out + A, 16)) {
            return it;
        }
    }
    return 0;
}
/* ---- tail-biting convolutional code, rate 1/3 (CL_TS 36.212 5.1.3.1) ---- */
/* The three bits the coder sends for each state and input. */
static const uint8_t *conv_out(void)
{
    static uint8_t out[128];
    static bool rdy;
    if (!rdy) {
        for (int s = 0; s < 128; s++) {
            static const uint8_t P[3] = {0133, 0171, 0165};
            out[s] = 0;
            for (int i = 0; i < 3; i++) {
                out[s] |= parity(s & P[i]) << i;
            }
        }
        rdy = true;
    }
    return out;
}
/* One step of the Viterbi: pm, each state's metric; br, each output's. Returns
 * which of its two ways into each state won. */
static uint64_t conv_step(float *pm, const float *br, const uint8_t *out)
{
    float nw[64];
    uint64_t w = 0;
    float mx = -1e30f;
    for (int d = 0; d < 64; d++) {
        const int u = d >> 5;
        const int s0 = (d & 31) << 1;
        const float x = pm[s0] + br[out[u << 6 | s0]];
        const float y = pm[s0 | 1] + br[out[u << 6 | s0 | 1]];
        if (y > x) {
            nw[d] = y;
            w |= 1ull << d;
        } else {
            nw[d] = x;
        }
        if (nw[d] > mx) {
            mx = nw[d];
        }
    }
    for (int d = 0; d < 64; d++) {
        pm[d] = nw[d] - mx;
    }
    return w;
}

bool cl_conv(const float *e, int E, int K, uint8_t *b)
{
    const int Rw = (K + 31) / 32;
    const int nd = 32 * Rw - K;
    static float a[3][CL_CONV_MAX];
    static uint16_t ix[CL_CONV_MAX];
    int m = 0;
    memset(a, 0, sizeof a);
    for (int c = 0; c < 32; c++) {
        for (int r = 0; r < Rw; r++) {
            const int i = 32 * r + CL_CPERM[c] - nd;
            if (i >= 0) {
                ix[m++] = (uint16_t)i;
            }
        }
    }
    for (int i = 0, s = 0, j = 0; i < E; i++) {
        a[s][ix[j]] += e[i];
        if (++j == K) {
            j = 0;
            if (++s == 3) {
                s = 0;
            }
        }
    }
    /* Round the ends, which are one: a short message whole, a long one by as
     * much as the code remembers. */
    const int turn = K < CL_CONV_TURN ? K : CL_CONV_TURN;
    const int steps = K + 2 * turn;
    const uint8_t *out = conv_out();
    float pm[64] = {0};
    static uint64_t tb[CL_CONV_MAX + 2 * CL_CONV_TURN];
    for (int t = 0; t < steps; t++) {
        float br[8];
        const int i = (t + K - turn) % K;
        for (int v = 0; v < 8; v++) {
            br[v] =
                (v & 1 ? -a[0][i] : a[0][i]) + (v & 2 ? -a[1][i] : a[1][i]) + (v & 4 ? -a[2][i] : a[2][i]);
        }
        tb[t] = conv_step(pm, br, out);
    }
    int s = 0;
    for (int d = 1; d < 64; d++) {
        if (pm[d] > pm[s]) {
            s = d;
        }
    }
    bool any = false;
    for (int t = steps - 1; t >= turn; t--) {
        if (t < turn + K) {
            b[t - turn] = (uint8_t)(s >> 5);
            any |= s >> 5;
        }
        s = (s & 31) << 1 | ((tb[t] >> s) & 1);
    }
    return any;
}
int cl_conv_msg(const float *e, int E, int size, uint8_t *b)
{
    if (!cl_conv(e, E, size + 16, b)) {
        return -1;
    }
    bool any = false;
    for (int i = 0; i < size; i++) {
        any |= b[i];
    }
    return any ? (int)(cl_crc(b, size, 0x1021, 16, 0) ^ cl_bits(b + size, 16)) : -1;
}
/* ---- cl_turbo code (CL_TS 36.212 5.1.3.2, 5.1.4.1) ---- */
void cl_turbo_soft(const float *e, int E, int K, int rv, float (*acc)[CL_TURBO_MAX])
{
    const int D = K + 4;
    const int Rw = (D + 31) / 32;
    const int Kp = 32 * Rw;
    const int nd = Kp - D;
    const int Nc = 3 * Kp;
    static int16_t w[3 * 2272];
    for (int k = 0; k < Kp; k++) {
        const int i = (CL_TPERM[k / Rw] + 32 * (k % Rw));
        w[k] = i >= nd ? i - nd : -1;
        w[Kp + 2 * k] = i >= nd ? CL_TURBO_MAX + i - nd : -1;
        const int j = (i + 1) % Kp;
        w[Kp + 2 * k + 1] = j >= nd ? 2 * CL_TURBO_MAX + j - nd : -1;
    }
    int p = Rw * (2 * ((Nc + 8 * Rw - 1) / (8 * Rw)) * rv + 2);
    p %= Nc;
    float *f = (float *)acc;
    for (int i = 0; i < E; i++) {
        while (w[p] < 0) {
            if (++p == Nc) {
                p = 0;
            }
        }
        f[w[p]] += e[i];
        if (++p == Nc) {
            p = 0;
        }
    }
}
/* The turbo code's trellis: where each state goes on each bit, and the parity
 * it sends. */
static uint8_t s_next[8][2];
static uint8_t s_par[8][2];
static void trellis(void)
{
    static bool ready;
    if (ready) {
        return;
    }
    ready = true;
    for (int q = 0; q < 8; q++) {
        for (int u = 0; u < 2; u++) {
            const int s1 = q >> 2 & 1;
            const int s2 = q >> 1 & 1;
            const int s3 = q & 1;
            const int a = u ^ s2 ^ s3;
            s_next[q][u] = a << 2 | s1 << 1 | s2;
            s_par[q][u] = a ^ s1 ^ s3;
        }
    }
}
/* One step forward: a, the states' metrics; b, the next ones'. x and y: half
 * the likelihoods of the bit and its parity. */
static void bcjr_ahead(const float *a, float *b, float x, float y)
{
    float mx = -1e30f;
    for (int q = 0; q < 8; q++) {
        b[q] = -1e9f;
    }
    for (int q = 0; q < 8; q++) {
        for (int u = 0; u < 2; u++) {
            const float v = a[q] + (u ? -x : x) + (s_par[q][u] ? -y : y);
            if (v > b[s_next[q][u]]) {
                b[s_next[q][u]] = v;
            }
        }
    }
    for (int q = 0; q < 8; q++) {
        if (b[q] > mx) {
            mx = b[q];
        }
    }
    for (int q = 0; q < 8; q++) {
        b[q] -= mx;
    }
}
/* One step back over B, a being the metrics forward. Returns the bit's
 * likelihood. */
static float bcjr_back(const float *a, float *B, float x, float y)
{
    float m[2] = {-1e30f, -1e30f};
    float C[8];
    float mx = -1e30f;
    for (int q = 0; q < 8; q++) {
        C[q] = -1e30f;
        for (int u = 0; u < 2; u++) {
            const float v = B[s_next[q][u]] + (u ? -x : x) + (s_par[q][u] ? -y : y);
            if (v > C[q]) {
                C[q] = v;
            }
            if (a[q] + v > m[u]) {
                m[u] = a[q] + v;
            }
        }
        if (C[q] > mx) {
            mx = C[q];
        }
    }
    for (int q = 0; q < 8; q++) {
        B[q] = C[q] - mx;
    }
    return m[0] - m[1];
}

static void bcjr(const float *s, const float *z, const float *la, int K, float *L)
{
    static float A[CL_TURBO_MAX + 4][8];
    trellis();
    const int N = K + 3;
    float B[8];
    for (int q = 0; q < 8; q++) {
        A[0][q] = q ? -1e9f : 0;
        B[q] = A[0][q];
    }
    for (int t = 0; t < N; t++) {
        bcjr_ahead(A[t], A[t + 1], .5f * (s[t] + (t < K ? la[t] : 0)), .5f * z[t]);
    }
    for (int t = N - 1; t >= 0; t--) {
        const float l = bcjr_back(A[t], B, .5f * (s[t] + (t < K ? la[t] : 0)), .5f * z[t]);
        if (t < K) {
            L[t] = l;
        }
    }
}
int cl_turbo(float (*d)[CL_TURBO_MAX], int A, int K, uint8_t *out)
{
    static float xs[CL_TURBO_MAX];
    static float xi[CL_TURBO_MAX];
    static float z1[CL_TURBO_MAX];
    static float z2[CL_TURBO_MAX];
    static float la[CL_TURBO_MAX];
    static float lb[CL_TURBO_MAX];
    static float L[CL_TURBO_MAX];
    static uint16_t pi[CL_TURBO_MAX];
    int ix = 0;
    while (CL_CB[ix] != K) {
        ix++;
    }
    const int F = K - A - 24;
    float top = 1e-9f;
    for (int j = 0; j < 3; j++) {
        for (int i = 0; i < K + 4; i++) {
            if (fabsf(d[j][i]) > top) {
                top = fabsf(d[j][i]);
            }
        }
    }
    for (uint32_t i = 0; i < (uint32_t)K; i++) {
        pi[i] = (uint32_t)(((uint64_t)CL_F1[ix] * i + (uint64_t)CL_F2[ix] * i * i) % K);
    }
    memcpy(xs, d[0], K * 4);
    memcpy(z1, d[1], K * 4);
    memcpy(z2, d[2], K * 4);
    for (int i = 0; i < F; i++) {
        xs[i] = 2 * top;
    }
    for (int i = 0; i < K; i++) {
        xi[i] = xs[pi[i]];
    }
    xs[K] = d[0][K];
    xs[K + 1] = d[2][K];
    xs[K + 2] = d[1][K + 1];
    z1[K] = d[1][K];
    z1[K + 1] = d[0][K + 1];
    z1[K + 2] = d[2][K + 1];
    xi[K] = d[0][K + 2];
    xi[K + 1] = d[2][K + 2];
    xi[K + 2] = d[1][K + 3];
    z2[K] = d[1][K + 2];
    z2[K + 1] = d[0][K + 3];
    z2[K + 2] = d[2][K + 3];
    memset(la, 0, K * 4);
    for (int it = 1; it <= 8; it++) {
        static float le[CL_TURBO_MAX];
        bcjr(xs, z1, la, K, L);
        for (int i = 0; i < K; i++) {
            le[i] = L[i] - xs[i] - la[i];
        }
        for (int i = 0; i < K; i++) {
            lb[i] = le[pi[i]];
        }
        bcjr(xi, z2, lb, K, L);
        int any = 0;
        static uint8_t b[CL_TURBO_MAX];
        for (int i = 0; i < K; i++) {
            la[pi[i]] = L[i] - xi[i] - lb[i];
            b[pi[i]] = L[i] < 0;
        }
        for (int i = F; i < K; i++) {
            any |= b[i];
        }
        if (any && cl_crc(b + F, A, 0x864CFB, 24, 0) == cl_bits(b + F + A, 24)) {
            memcpy(out, b + F, A);
            return it;
        }
    }
    return 0;
}
