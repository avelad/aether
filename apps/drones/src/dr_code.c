#include "dr_code.h"

#include <math.h>
#include <string.h>

#define K      1408 /* bits: the block and its CRC */
#define D      (K + 4)
#define ROWS   45 /* the sub-block interleaver's: 32 columns of them hold D */
#define NULLS  (32 * ROWS - D)
#define PASSES 8
/* An all-zero block's frame is the scrambling sequence itself: descrambled,
 * every soft bit leans to 0. A message's lean by their padding, under 0.2. */
#define ZEROS_LEAN 0.4f

static uint16_t s_place[DR_SOFT]; /* the coded bit each soft bit is of */
static uint16_t s_pi[K];
static uint8_t s_scramble[DR_SOFT];
static uint8_t s_next[8][2];
static uint8_t s_par[8][2];

static void scrambling(void)
{
    uint32_t a = 1;
    uint32_t b = 0x12345678;
    for (int i = -1600; i < DR_SOFT; i++) {
        if (i >= 0) {
            s_scramble[i] = (a ^ b) & 1;
        }
        const uint32_t x = ((a >> 3) ^ a) & 1;
        const uint32_t y = ((b >> 3) ^ (b >> 2) ^ (b >> 1) ^ b) & 1;
        a = (a >> 1) | (x << 30);
        b = (b >> 1) | (y << 30);
    }
}
/* TS 36.212 5.1.4.1 with redundancy version 0. */
static void rate_matching(void)
{
    static const uint8_t COLUMN[32] = {0, 16, 8, 24, 4, 20, 12, 28, 2, 18, 10, 26, 6, 22, 14, 30,
                                       1, 17, 9, 25, 5, 21, 13, 29, 3, 19, 11, 27, 7, 23, 15, 31};
    const int kp = 32 * ROWS;
    int n = 0;
    for (int j = 2 * ROWS; n < DR_SOFT; j++) {
        const int w = j % (3 * kp);
        int stream = 0;
        int i;
        if (w < kp) {
            i = w % ROWS * 32 + COLUMN[w / ROWS];
        } else {
            const int k = (w - kp) / 2;
            stream = 1 + (w - kp) % 2;
            i = k % ROWS * 32 + COLUMN[k / ROWS];
            if (stream == 2) {
                i = (i + 1) % kp;
            }
        }
        if (i >= NULLS) {
            s_place[n++] = (uint16_t)(stream * D + i - NULLS);
        }
    }
}
static void trellis(void)
{
    for (int q = 0; q < 8; q++) {
        for (int u = 0; u < 2; u++) {
            const int s1 = q >> 2 & 1;
            const int s2 = q >> 1 & 1;
            const int s3 = q & 1;
            const int a = u ^ s2 ^ s3;
            s_next[q][u] = (uint8_t)(a << 2 | s1 << 1 | s2);
            s_par[q][u] = (uint8_t)(a ^ s1 ^ s3);
        }
    }
}
static void tables(void)
{
    static bool ready;
    if (ready) {
        return;
    }
    scrambling();
    rate_matching();
    trellis();
    for (uint32_t i = 0; i < K; i++) {
        s_pi[i] = (uint16_t)((43 * i + 88 * i % K * i) % K);
    }
    ready = true;
}

/* One step forward: a, the states' metrics; b, the next ones'. x and y: half
 * the likelihoods of the bit and its parity. */
static void ahead(const float *a, float *b, float x, float y)
{
    float top = -1e30f;
    for (int q = 0; q < 8; q++) {
        b[q] = -1e9f;
    }
    for (int q = 0; q < 8; q++) {
        for (int u = 0; u < 2; u++) {
            const float v = a[q] + (u ? -x : x) + (s_par[q][u] ? -y : y);
            float *to = &b[s_next[q][u]];
            *to = v > *to ? v : *to;
        }
    }
    for (int q = 0; q < 8; q++) {
        top = b[q] > top ? b[q] : top;
    }
    for (int q = 0; q < 8; q++) {
        b[q] -= top;
    }
}
/* One step back over B, a being the metrics forward. Returns the bit's
 * likelihood. */
static float back(const float *a, float *B, float x, float y)
{
    float m[2] = {-1e30f, -1e30f};
    float c[8];
    float top = -1e30f;
    for (int q = 0; q < 8; q++) {
        c[q] = -1e30f;
        for (int u = 0; u < 2; u++) {
            const float v = B[s_next[q][u]] + (u ? -x : x) + (s_par[q][u] ? -y : y);
            c[q] = v > c[q] ? v : c[q];
            m[u] = a[q] + v > m[u] ? a[q] + v : m[u];
        }
        top = c[q] > top ? c[q] : top;
    }
    for (int q = 0; q < 8; q++) {
        B[q] = c[q] - top;
    }
    return m[0] - m[1];
}
static void bcjr(const float *s, const float *z, const float *la, float *L)
{
    static float A[D][8];
    float B[8];
    for (int q = 0; q < 8; q++) {
        A[0][q] = q ? -1e9f : 0;
        B[q] = A[0][q];
    }
    for (int t = 0; t < K + 3; t++) {
        ahead(A[t], A[t + 1], .5f * (s[t] + (t < K ? la[t] : 0)), .5f * z[t]);
    }
    for (int t = K + 2; t >= 0; t--) {
        const float l = back(A[t], B, .5f * (s[t] + (t < K ? la[t] : 0)), .5f * z[t]);
        if (t < K) {
            L[t] = l;
        }
    }
}

static uint32_t crc24a(const uint8_t *p, int n)
{
    uint32_t r = 0;
    for (int i = 0; i < n; i++) {
        r ^= (uint32_t)p[i] << 16;
        for (int k = 0; k < 8; k++) {
            r = (r & 0x800000 ? r << 1 ^ 0x864cfb : r << 1) & 0xffffff;
        }
    }
    return r;
}

/* The max-log decoder overrates what it learns: each half's news is scaled. */
#define TRUST .75f

static bool turbo(const float *d, uint8_t block[DR_BLOCK])
{
    static float s1[D];
    static float s2[D];
    static float z1[D];
    static float z2[D];
    static float la[K];
    static float lb[K];
    static float L[K];
    const float *d0 = d;
    const float *d1 = d + D;
    const float *d2 = d + 2 * D;
    memcpy(s1, d0, K * sizeof *s1);
    memcpy(z1, d1, K * sizeof *z1);
    memcpy(z2, d2, K * sizeof *z2);
    for (int i = 0; i < K; i++) {
        s2[i] = d0[s_pi[i]];
    }
    /* The tails, as TS 36.212 5.1.3.2.2 spreads them. */
    s1[K] = d0[K];
    z1[K] = d1[K];
    s1[K + 1] = d2[K];
    z1[K + 1] = d0[K + 1];
    s1[K + 2] = d1[K + 1];
    z1[K + 2] = d2[K + 1];
    s2[K] = d0[K + 2];
    z2[K] = d1[K + 2];
    s2[K + 1] = d2[K + 2];
    z2[K + 1] = d0[K + 3];
    s2[K + 2] = d1[K + 3];
    z2[K + 2] = d2[K + 3];
    memset(la, 0, sizeof la);
    for (int pass = 0; pass < PASSES; pass++) {
        uint8_t bytes[K / 8] = {0};
        bcjr(s1, z1, la, L);
        for (int i = 0; i < K; i++) {
            la[i] = TRUST * (L[i] - s1[i] - la[i]);
        }
        for (int i = 0; i < K; i++) {
            lb[i] = la[s_pi[i]];
        }
        bcjr(s2, z2, lb, L);
        bool any = false;
        for (int i = 0; i < K; i++) {
            const int at = s_pi[i];
            la[at] = TRUST * (L[i] - s2[i] - lb[i]);
            if (L[i] < 0) {
                bytes[at / 8] |= (uint8_t)(0x80 >> at % 8);
                any = true;
            }
        }
        if (any && crc24a(bytes, K / 8) == 0) {
            memcpy(block, bytes, DR_BLOCK);
            return true;
        }
    }
    return false;
}

dr_code_t dr_decode(const float soft[DR_SOFT], uint8_t block[DR_BLOCK])
{
    static float d[3 * D];
    tables();
    memset(d, 0, sizeof d);
    float lean = 0;
    float all = 1e-20f;
    for (int i = 0; i < DR_SOFT; i++) {
        const float v = s_scramble[i] ? -soft[i] : soft[i];
        d[s_place[i]] += v;
        lean += v;
        all += fabsf(v);
    }
    if (lean > ZEROS_LEAN * all) {
        /* Nearly empty: zeros but for a few bytes and the CRC, or zeros. */
        if (turbo(d, block)) {
            return DR_CODE_OK;
        }
        memset(block, 0, DR_BLOCK);
        return DR_CODE_ZEROS;
    }
    return turbo(d, block) ? DR_CODE_OK : DR_CODE_BAD;
}

uint16_t dr_crc16(const uint8_t *p, int n)
{
    uint16_t r = 0x3692;
    for (int i = 0; i < n; i++) {
        r ^= p[i];
        for (int k = 0; k < 8; k++) {
            r = r & 1 ? r >> 1 ^ 0x8408 : r >> 1;
        }
    }
    return r;
}
