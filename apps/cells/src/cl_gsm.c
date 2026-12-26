/* The GSM beacon reader (cl_gsm.h). */
#include "cl_gsm.h"

#include <math.h>
#include <string.h>

#include "cl_dsp.h"

#define SPS  2 /* the equaliser's samples a symbol */
#define TAPS 5 /* the channel's length, symbols */
#define ST   16
/* From I/Q at 250 kS/s to 541,667: 13 out for each 6 in. */
#define UP   13
#define DOWN 6
#define HALF 10

/* ------------------------------------------------------------------ tones */

/* Mixed down by the tone's frequency and summed by eights: 32 us a step. */
#define LUMP  8
#define SPAN  16 /* steps: 512 us of the burst's 546 */
#define MID   8 /* the bin of no error */
#define BINS  (2 * MID + 1)
#define STEPS 4096 /* 131 ms */
static cf s_step[STEPS];
static float s_energy[STEPS];

static float tone_at(int k, float *off, float *level)
{
    static cf turn[BINS][SPAN];
    if (turn[0][0].re == 0) {
        for (int b = 0; b < BINS; b++) {
            for (int i = 0; i < SPAN; i++) {
                const double hz = (b - MID) * (double)CL_G_PULL / (BINS / 2.0);
                turn[b][i] = rot(-CL_2PI * hz * i * LUMP / CL_G_RATE);
            }
        }
    }
    float energy = 1e-6f;
    for (int i = 0; i < SPAN; i++) {
        energy += s_energy[k + i];
    }
    float p[BINS] = {0};
    int best = 0;
    for (int b = 0; b < BINS; b++) {
        cf sum = {0, 0};
        for (int i = 0; i < SPAN; i++) {
            const cf v = mul(s_step[k + i], turn[b][i]);
            sum.re += v.re;
            sum.im += v.im;
        }
        p[b] = mag2(sum);
        best = p[b] > p[best] ? b : best;
    }
    float at = (float)(best - MID);
    float peak = p[best];
    if (peak < 0.25f * energy * SPAN * LUMP) {
        return 0; /* nothing like a tone: most of the time */
    }
    /* Between bins: where the parabola through the amplitudes says, and there
     * once more, for halfway a bin sees two thirds of it. */
    if (best > 0 && best < BINS - 1) {
        const float l = sqrtf(p[best - 1]);
        const float m = sqrtf(p[best]);
        const float r = sqrtf(p[best + 1]);
        at += 0.5f * (l - r) / (l - 2 * m + r - 1e-6f);
        cf sum = {0, 0};
        for (int i = 0; i < SPAN; i++) {
            const cf v = mul(s_step[k + i],
                rot(-CL_2PI * at * (double)CL_G_PULL / (BINS / 2.0) * i * LUMP / CL_G_RATE));
            sum.re += v.re;
            sum.im += v.im;
        }
        peak = mag2(sum) > peak ? mag2(sum) : peak;
    }
    *off = at * (float)CL_G_PULL / (BINS / 2.0f);
    /* What summing by eights takes from a tone off the middle. */
    const float x = (float)M_PI * *off * LUMP / CL_G_RATE;
    const float loss = fabsf(x) < 0.01f ? 1 : sinf(x) / x;
    peak /= loss * loss;
    *level = 10 * log10f(peak / (SPAN * LUMP * SPAN * LUMP) + 1e-3f);
    const float share = peak / (energy * SPAN * LUMP);
    return share > 1 ? 1 : share;
}

int cl_gsm_tones(const int16_t *iq, int n, cl_tone_t *out, int max)
{
    float mr;
    float mi;
    cl_mean(iq, n, &mr, &mi);
    const int steps = n / LUMP < STEPS ? n / LUMP : STEPS;
    /* The tone's phase over a whole step is a fixed turn; within one, eight. */
    cf in[LUMP];
    for (int i = 0; i < LUMP; i++) {
        in[i] = rot(-CL_2PI * CL_G_TONE * i / CL_G_RATE);
    }
    for (int k = 0; k < steps; k++) {
        cf sum = {0, 0};
        float e = 0;
        for (int i = 0; i < LUMP; i++) {
            const cf x = {iq[2 * (k * LUMP + i)] - mr, iq[2 * (k * LUMP + i) + 1] - mi};
            const cf v = mul(x, in[i]);
            sum.re += v.re;
            sum.im += v.im;
            e += mag2(x);
        }
        s_step[k] = mul(sum, rot(-CL_2PI * CL_G_TONE * k * LUMP / CL_G_RATE));
        s_energy[k] = e;
    }
    /* The best in each stretch no longer than two tones can be apart. */
    enum {
        APART = 500 / LUMP
    };
    int count = 0;
    cl_tone_t best = {.share = 0};
    for (int k = 0; k + SPAN <= steps; k++) {
        cl_tone_t t = {.at = k * LUMP};
        t.share = tone_at(k, &t.off, &t.level);
        if (best.share > 0 && t.at - best.at > APART * LUMP) {
            if (count < max) {
                out[count++] = best;
            }
            best.share = 0;
        }
        if (t.share > 0.5f && t.share > best.share) {
            best = t;
        }
    }
    if (best.share > 0 && count < max) {
        out[count++] = best;
    }
    return count;
}

/* ------------------------------------------------------------------ bursts */

/* m samples at two a symbol from `start` on, the offset taken out. Outside the
 * samples there is silence. */
static void resample(const int16_t *iq, int n, double start, float off, cf *y, int m)
{
    static float taps[UP][2 * HALF];
    if (taps[0][HALF - 1] == 0) {
        for (int p = 0; p < UP; p++) {
            for (int i = 0; i < 2 * HALF; i++) {
                /* From the point wanted, p/13 past sample HALF - 1, to sample i. */
                const double t = i - (HALF - 1) - (double)p / UP;
                const double w = 1 - (t / HALF) * (t / HALF);
                const double arg = 0.92 * M_PI * t;
                const double sinc = fabs(t) < 1e-9 ? 0.92 : 0.92 * sin(arg) / arg;
                taps[p][i] = w > 0 ? (float)(sinc * pow(w, 1.5)) : 0;
            }
        }
    }
    float mr;
    float mi;
    cl_mean(iq, n, &mr, &mi);
    const int from = (int)floor(start * UP + 0.5);
    const double turn = -CL_2PI * (double)off * DOWN / UP / CL_G_RATE;
    for (int k = 0; k < m; k++) {
        const int at = from + k * DOWN;
        const int whole = at >= 0 ? at / UP : -((UP - 1 - at) / UP);
        const float *h = taps[at - whole * UP];
        cf v = {0, 0};
        for (int i = 0; i < 2 * HALF; i++) {
            const int s = whole + i - (HALF - 1);
            if (s >= 0 && s < n) {
                v.re += h[i] * (iq[2 * s] - mr);
                v.im += h[i] * (iq[2 * s + 1] - mi);
            }
        }
        y[k] = mul(v, rot(turn * k));
    }
}

/* x times i to the k. */
static cf quarter(cf x, int k)
{
    switch (k & 3) {
    case 1:
        return (cf){-x.im, x.re};
    case 2:
        return (cf){-x.re, -x.im};
    case 3:
        return (cf){x.im, -x.re};
    default:
        return x;
    }
}

/* Least squares of the channel over a known sequence: the inverse of its
 * normal equations. */
static void normal_inverse(const int8_t *t, int n, float inv[TAPS][TAPS])
{
    float a[TAPS][2 * TAPS] = {{0}};
    for (int i = 0; i < TAPS; i++) {
        for (int j = 0; j < TAPS; j++) {
            for (int k = TAPS - 1; k < n; k++) {
                a[i][j] += (float)(t[k - i] * t[k - j]);
            }
        }
        a[i][TAPS + i] = 1;
    }
    for (int i = 0; i < TAPS; i++) { /* positive definite: no pivoting */
        const float d = 1 / a[i][i];
        for (int j = 0; j < 2 * TAPS; j++) {
            a[i][j] *= d;
        }
        for (int r = 0; r < TAPS; r++) {
            const float f = a[r][i];
            for (int j = 0; r != i && j < 2 * TAPS; j++) {
                a[r][j] -= f * a[i][j];
            }
        }
    }
    for (int i = 0; i < TAPS; i++) {
        memcpy(inv[i], a[i] + TAPS, sizeof inv[i]);
    }
}

#define NSYM  148
#define SLIDE 5 /* half symbols tried each way */
#define BLEN  (NSYM + TAPS)
typedef struct {
    cf h[SPS][TAPS];
    int shift;
    float fault; /* what the channel does not explain, a share */
    float noise;
} chan_t;

/* The channel, and where the burst really starts, from its known part: symbols
 * `at` to at + n - 1 of the burst; y[SLIDE] is where it should start. */
static void channel(const cf *y, const int8_t *t, int n, int at, chan_t *c)
{
    float inv[TAPS][TAPS];
    normal_inverse(t, n, inv);
    c->fault = 9;
    for (int o = -SLIDE; o <= SLIDE; o++) {
        chan_t x = {.shift = o};
        float left = 0;
        float all = 1e-9f;
        for (int p = 0; p < SPS; p++) {
            cf b[TAPS] = {{0, 0}};
            cf v[64];
            for (int k = TAPS - 1; k < n; k++) {
                v[k] = quarter(y[SLIDE + o + p + SPS * (at + k)], -(at + k));
                all += mag2(v[k]);
                for (int i = 0; i < TAPS; i++) {
                    b[i].re += (float)t[k - i] * v[k].re;
                    b[i].im += (float)t[k - i] * v[k].im;
                }
            }
            for (int i = 0; i < TAPS; i++) {
                for (int j = 0; j < TAPS; j++) {
                    x.h[p][i].re += inv[i][j] * b[j].re;
                    x.h[p][i].im += inv[i][j] * b[j].im;
                }
            }
            for (int k = TAPS - 1; k < n; k++) {
                cf e = v[k];
                for (int i = 0; i < TAPS; i++) {
                    e.re -= (float)t[k - i] * x.h[p][i].re;
                    e.im -= (float)t[k - i] * x.h[p][i].im;
                }
                left += mag2(e);
            }
        }
        if (left / all < c->fault) {
            *c = x;
            c->fault = left / all;
            c->noise = left / (float)(SPS * (n - TAPS + 1)) + 1e-6f;
        }
    }
}

/* What the channel makes of each symbol sent from each state. */
static void expected(const chan_t *c, cf out[SPS][2][ST])
{
    for (int p = 0; p < SPS; p++) {
        for (int x = 0; x < 2; x++) {
            for (int s = 0; s < ST; s++) { /* the state's lowest bit is the last symbol */
                cf v = c->h[p][0];
                v = x ? (cf){-v.re, -v.im} : v;
                for (int j = 1; j < TAPS; j++) {
                    const float sign = s >> (j - 1) & 1 ? -1 : 1;
                    v.re += sign * c->h[p][j].re;
                    v.im += sign * c->h[p][j].im;
                }
                out[p][x][s] = v;
            }
        }
    }
}
/* How well a symbol's samples fit each of them. */
static void fits(const cf *v, cf expect[SPS][2][ST], float scale, float g[2][ST])
{
    for (int x = 0; x < 2; x++) {
        for (int s = 0; s < ST; s++) {
            float d = 0;
            for (int p = 0; p < SPS; p++) {
                const cf e = {v[p].re - expect[p][x][s].re, v[p].im - expect[p][x][s].im};
                d += mag2(e);
            }
            g[x][s] = -d * scale;
        }
    }
}
/* One symbol forward: the best path into each state. */
static void forward(const float *a, float g[2][ST], float *to)
{
    float top = -1e18f;
    for (int t = 0; t < ST; t++) {
        /* Into t: its lowest bit was sent, from either value of the oldest. */
        const int x = t & 1;
        const int s = t >> 1;
        const float u = a[s] + g[x][s];
        const float w = a[s + ST / 2] + g[x][s + ST / 2];
        to[t] = u > w ? u : w;
        top = to[t] > top ? to[t] : top;
    }
    for (int t = 0; t < ST; t++) {
        to[t] -= top;
    }
}

/* The burst's soft bits, positive for 0: forward and backward over the
 * channel's sixteen states, the best path taken for all of them. */
static void equalise(const cf *y, const chan_t *c, float *soft)
{
    enum {
        K = NSYM + TAPS - 1
    };
    static float g[K][2][ST];
    static float a[K + 1][ST];
    cf expect[SPS][2][ST];
    expected(c, expect);
    const float scale = 1 / c->noise;
    for (int k = 0; k < K; k++) {
        cf v[SPS];
        for (int p = 0; p < SPS; p++) {
            v[p] = quarter(y[SLIDE + c->shift + p + SPS * k], -k);
        }
        fits(v, expect, scale, g[k]);
    }
    memset(a[0], 0, sizeof a[0]);
    for (int k = 0; k < K; k++) {
        forward(a[k], g[k], a[k + 1]);
    }
    float b[ST] = {0};
    for (int k = K - 1; k >= 0; k--) {
        float was[ST];
        float best[2] = {-1e18f, -1e18f};
        float top = -1e18f;
        for (int s = 0; s < ST; s++) {
            float v[2];
            for (int x = 0; x < 2; x++) {
                v[x] = g[k][x][s] + b[(s << 1 & (ST - 1)) | x];
                best[x] = a[k][s] + v[x] > best[x] ? a[k][s] + v[x] : best[x];
            }
            was[s] = v[0] > v[1] ? v[0] : v[1];
            top = was[s] > top ? was[s] : top;
        }
        for (int s = 0; s < ST; s++) {
            b[s] = was[s] - top;
        }
        if (k < NSYM) {
            soft[k] = clipf(best[0] - best[1], 40);
        }
    }
}

static int8_t s_train[9][64]; /* the eight of the normal burst, and the synchronisation burst's */
static const int8_t *training(int which, int *n)
{
    static const char *const TEXT[9] = {
        "00100101110000100010010111",
        "00101101110111100010110111",
        "01000011101110100100001110",
        "01000111101101000100011110",
        "00011010111001000001101011",
        "01001110101100000100111010",
        "10100111110110001010011111",
        "11101111000100101110111100",
        "1011100101100010000001000000111100101101010001010111011000011011",
    };
    *n = which == 8 ? 64 : 26;
    for (int i = 0; i < *n; i++) {
        s_train[which][i] = TEXT[which][i] == '1' ? -1 : 1;
    }
    return s_train[which];
}

/* One burst: its soft bits, and *start moved to where it was. */
static float burst(const int16_t *iq, int n, double *start, float off, int train, float *soft)
{
    static cf y[2 * SLIDE + SPS * BLEN]; /* too much for a task's stack, as below */
    int len;
    const int8_t *t = training(train, &len);
    chan_t c = {.noise = 1};
    resample(iq, n, *start - (double)SLIDE * DOWN / UP, off, y, 2 * SLIDE + SPS * BLEN);
    channel(y, t, len, train == 8 ? 42 : 61, &c);
    equalise(y, &c, soft);
    *start += (double)c.shift * DOWN / UP;
    return c.fault;
}

/* ------------------------------------------------------------------- codes */

/* The rate 1/2 code of both channels, 1 + D3 + D4 and 1 + D + D3 + D4: n bits,
 * the last four of them its tail. */
#define CONV_MAX 228
static void viterbi(const float *soft, int n, uint8_t *out)
{
    static uint16_t from[CONV_MAX];
    float m[ST];
    for (int s = 0; s < ST; s++) {
        m[s] = s ? -1e9f : 0;
    }
    for (int k = 0; k < n; k++) {
        float next[ST];
        from[k] = 0;
        for (int t = 0; t < ST; t++) {
            const int x = t & 1;
            float v[2];
            for (int old = 0; old < 2; old++) {
                const int s = (t >> 1) | old * ST / 2;
                const int common = x ^ (s >> 2 & 1) ^ (s >> 3 & 1);
                v[old] = m[s] + (common ? -soft[2 * k] : soft[2 * k]) +
                         (common ^ (s & 1) ? -soft[2 * k + 1] : soft[2 * k + 1]);
            }
            const int old = v[1] > v[0];
            next[t] = v[old];
            from[k] |= (uint16_t)(old << t);
        }
        memcpy(m, next, sizeof m);
    }
    int t = 0;
    for (int k = n - 1; k >= 0; k--) {
        out[k] = t & 1;
        t = (t >> 1) | (from[k] >> t & 1) * ST / 2;
    }
}

/* n bits followed by w check bits, which are sent inverted. */
static bool checked(const uint8_t *b, int n, uint64_t poly, int w)
{
    uint64_t r = 0;
    for (int i = 0; i < n; i++) {
        const uint64_t feed = (r >> (w - 1) ^ b[i]) & 1;
        r = (r << 1) & ((1ull << w) - 1);
        r ^= feed ? poly : 0;
    }
    for (int i = 0; i < w; i++) {
        if ((r >> (w - 1 - i) & 1) == b[n + i]) {
            return false;
        }
    }
    return true;
}

static int gather(const uint8_t *b, const uint8_t *at, int n)
{
    int v = 0;
    for (int i = 0; i < n; i++) {
        v |= b[at[i]] << i;
    }
    return v;
}

/* TS 44.018 9.1.30a: the BSIC and the reduced frame number, scattered. */
static bool sch_bits(const float *coded, cl_sch_t *o)
{
    uint8_t u[39];
    viterbi(coded, 39, u);
    if (!checked(u, 25, 0x175, 10)) {
        return false;
    }
    static const uint8_t BSIC[6] = {2, 3, 4, 5, 6, 7};
    static const uint8_t T1[11] = {23, 8, 9, 10, 11, 12, 13, 14, 15, 0, 1};
    static const uint8_t T2[5] = {18, 19, 20, 21, 22};
    static const uint8_t T3[3] = {24, 16, 17};
    const int t1 = gather(u, T1, 11);
    const int t2 = gather(u, T2, 5);
    const int t3 = 10 * gather(u, T3, 3) + 1;
    if (t2 > 25 || t3 > 41) {
        return false;
    }
    o->bsic = gather(u, BSIC, 6);
    o->fn = 51 * 26 * t1 + 51 * ((t3 - t2 + 52) % 26) + t3;
    return true;
}

bool cl_gsm_sch(const int16_t *iq, int n, double *start, float off, cl_sch_t *out)
{
    enum {
        REACH = 90, /* half symbols each way: the tone's place is rough */
        LEN = 2 * REACH + SPS * 64
    };
    static cf y[LEN];
    int len;
    const int8_t *t = training(8, &len);
    const double known = *start + 42.0 * SPS * DOWN / UP;
    resample(iq, n, known - (double)REACH * DOWN / UP, off, y, LEN);
    float top = 0;
    int best = 0;
    for (int o = 0; o <= 2 * REACH; o++) {
        cf sum = {0, 0};
        float e = 1e-6f;
        for (int k = 0; k < 64; k++) {
            const cf v = quarter(y[o + SPS * k], -k);
            sum.re += (float)t[k] * v.re;
            sum.im += (float)t[k] * v.im;
            e += mag2(v);
        }
        const float m = mag2(sum) / (64 * e);
        if (m > top) {
            top = m;
            best = o;
        }
    }
    if (top < 0.1f) {
        return false;
    }
    *start += (double)(best - REACH) * DOWN / UP;
    float soft[NSYM];
    burst(iq, n, start, off, 8, soft);
    float coded[78];
    memcpy(coded, soft + 3, 39 * sizeof *soft);
    memcpy(coded + 39, soft + 106, 39 * sizeof *soft);
    return sch_bits(coded, out);
}

/* TS 45.003 4.1: four half-filled bursts of 114 bits to 23 octets. */
static bool block_bits(float (*e)[114], uint8_t *msg)
{
    static float c[456];
    uint8_t u[228];
    for (int k = 0; k < 456; k++) {
        c[k] = e[k % 4][2 * (49 * k % 57) + k % 8 / 4];
    }
    viterbi(c, 228, u);
    if (!checked(u, 184, 1ull << 26 | 1ull << 23 | 1ull << 17 | 1ull << 3 | 1, 40)) {
        return false;
    }
    for (int i = 0; i < 23; i++) {
        msg[i] = 0;
        for (int b = 0; b < 8; b++) {
            msg[i] |= (uint8_t)(u[8 * i + b] << b);
        }
    }
    return true;
}

bool cl_gsm_block(const int16_t *iq, int n, double start, float off, int bsic, uint8_t *msg, float *moved)
{
    static float e[4][114];
    double sum = 0;
    for (int b = 0; b < 4; b++) {
        float soft[NSYM];
        const double due = start + b * CL_G_FRAME;
        double at = due;
        burst(iq, n, &at, off, bsic & 7, soft);
        memcpy(e[b], soft + 3, 57 * sizeof *soft);
        memcpy(e[b] + 57, soft + 88, 57 * sizeof *soft);
        sum += at - due;
    }
    *moved = (float)(sum / 4);
    return block_bits(e, msg);
}

/* ---------------------------------------------------------------- messages */

static int list_bits(const uint8_t *b, int *at, int n)
{
    int v = 0;
    for (; n; n--, ++*at) {
        v = v << 1 | (*at < 128 ? b[*at / 8] >> (7 - *at % 8) & 1 : 0);
    }
    return v;
}
static void set_add(uint16_t *set, int *n, int max, int v)
{
    int i = *n;
    for (int k = 0; k < *n; k++) {
        if (set[k] == v) {
            return;
        }
    }
    if (*n == max) {
        return;
    }
    for (; i && set[i - 1] > v; i--) {
        set[i] = set[i - 1];
    }
    set[i] = (uint16_t)v;
    ++*n;
}

/* The ranges: each number is a node of a binary tree, counted from its parent
 * in half the parent's range (TS 44.018 annex J). */
static void range_list(const uint8_t *b, int at, int width, int origin, uint16_t *out, int *n, int max)
{
    int w[129] = {0};
    int count = 0;
    if (width < 1 || width > 10) { /* 1024 channels at most */
        return;
    }
    for (int bits = width, level = 1; bits > 0 && at + bits <= 128; bits--, level *= 2) {
        for (int i = 0; i < level && at + bits <= 128 && count < 128; i++) {
            const int v = list_bits(b, &at, bits);
            if (!v) {
                at = 128; /* the first empty one ends the list */
                break;
            }
            w[++count] = v;
        }
    }
    for (int k = 1; k <= count; k++) {
        int v = w[k];
        int node = k;
        int depth = 0;
        while (depth < width && node >> (depth + 1)) {
            depth++;
        }
        while (depth) {
            const int size = 1 << depth;
            const bool left = 2 * node < 3 * size;
            node -= left ? size / 2 : size;
            depth--;
            const int range = (1 << (width - depth)) - 1;
            v += w[node] - (left ? (range + 1) / 2 : 0);
            v = ((v - 1) % range + range) % range + 1;
        }
        set_add(out, n, max, (origin + v) & 1023);
    }
}

int cl_gsm_channels(const uint8_t *b, uint16_t *out, int max)
{
    int n = 0;
    int at = 7;
    if (!(b[0] & 0xC0)) { /* a bit for each of 1 to 124 */
        for (int i = 1; i <= 124; i++) {
            if (b[15 - (i - 1) / 8] >> ((i - 1) % 8) & 1) {
                set_add(out, &n, max, i);
            }
        }
        return n;
    }
    if ((b[0] & 0xC0) != 0x80) {
        return 0;
    }
    if (!(b[0] & 8)) {
        if (b[0] & 4) {
            set_add(out, &n, max, 0);
        }
        range_list(b, 6, 10, 0, out, &n, max);
        return n;
    }
    const int origin = list_bits(b, &at, 10);
    set_add(out, &n, max, origin);
    if ((b[0] & 6) == 6) { /* a bit for each after the first */
        for (int i = 1; at < 128; i++) {
            if (list_bits(b, &at, 1)) {
                set_add(out, &n, max, (origin + i) & 1023);
            }
        }
        return n;
    }
    range_list(b, at, 9 - (b[0] >> 1 & 3), origin, out, &n, max);
    return n;
}

/* The location area: network and code. False for digits that are none. */
static bool area(const uint8_t *b, cl_gsm_info_t *o)
{
    const int d[6] = {b[0] & 15, b[0] >> 4, b[1] & 15, b[2] & 15, b[2] >> 4, b[1] >> 4};
    for (int i = 0; i < 6; i++) {
        if (d[i] > 9 && !(i == 5 && d[i] == 15)) {
            return false;
        }
    }
    o->mcc = (uint16_t)(100 * d[0] + 10 * d[1] + d[2]);
    o->mnc_digits = d[5] == 15 ? 2 : 3;
    o->mnc = (uint16_t)(d[5] == 15 ? 10 * d[3] + d[4] : 100 * d[3] + 10 * d[4] + d[5]);
    o->lac = (uint16_t)(b[3] << 8 | b[4]);
    return true;
}

static void near_add(const uint8_t *list, cl_gsm_info_t *o)
{
    uint16_t more[128];
    int n = o->near_count;
    const int k = cl_gsm_channels(list, more, 128);
    for (int i = 0; i < k; i++) {
        set_add(o->near, &n, CL_G_NEAR, more[i]);
    }
    o->near_count = (uint8_t)n;
}

bool cl_gsm_parse(const uint8_t *m, cl_gsm_info_t *o)
{
    if (m[1] != 0x06) { /* radio resources, no skip */
        return false;
    }
    switch (m[2]) {
    case 0x19:
        o->own_count = (uint8_t)cl_gsm_channels(m + 3, o->own, CL_G_OWN);
        o->seen |= 1 << 1;
        return true;
    case 0x1a:
        near_add(m + 3, o);
        o->seen |= 1 << 2;
        return true;
    case 0x1b:
        if (!area(m + 5, o)) {
            return false;
        }
        o->ci = (uint16_t)(m[3] << 8 | m[4]);
        o->barred = m[16] >> 1 & 1;
        o->seen |= 1 << 3;
        return true;
    case 0x1c:
        if (!area(m + 3, o)) {
            return false;
        }
        o->seen |= 1 << 4;
        return true;
    case 0x02:
    case 0x03:
        near_add(m + 3, o);
        o->seen |= m[2] == 2 ? 1 << 5 : 1 << 6;
        return true;
    default:
        return false;
    }
}

uint32_t cl_arfcn_khz(int n)
{
    if (n >= 0 && n <= 124) {
        return 935000 + 200u * (unsigned)n;
    }
    if (n >= 975 && n <= 1023) {
        return 935000 - 200u * (unsigned)(1024 - n);
    }
    if (n >= 512 && n <= 885) {
        return 1805200 + 200u * (unsigned)(n - 512);
    }
    if (n >= 128 && n <= 251) {
        return 869200 + 200u * (unsigned)(n - 128);
    }
    return 0;
}
int cl_arfcn_900(uint32_t khz)
{
    if (khz % 200 || khz < 925200 || khz > 959800) {
        return -1;
    }
    return khz >= 935000 ? (int)(khz - 935000) / 200 : 1024 - (int)(935000 - khz) / 200;
}
