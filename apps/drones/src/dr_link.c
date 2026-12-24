#include "dr_link.h"

#include <math.h>
#include <string.h>

#include "dr_dsp.h"

/* All of it runs on the centre of the burst, 3.84 MS/s: a symbol is 256
 * samples with its carriers 15 kHz apart and 128 with 30. */
#define Q      (DR_BURST / 4)
#define COUNT  (Q * 24 / 25)
#define LONG   256
#define PREFIX 18  /* samples of a long symbol's, half in a short one */
#define USED   232 /* of its 256 carriers, inside the filter */
#define BLOCK  4   /* samples: the power is added up in these */
#define STEP   36  /* between two places looked at, twice the prefix */

static cf s_x[COUNT];
static float s_power[COUNT / BLOCK + 1]; /* up to each block */

static void centre(const int16_t *iq)
{
    static const int8_t FIR[16] = {-1, -2, -2, 1, 7, 15, 22, 27, 27, 22, 15, 7, 1, -2, -2, -1};
    static cf q[Q];
    int32_t mr = 0;
    int32_t mi = 0;
    for (int n = 0; n < DR_BURST; n++) {
        mr += iq[2 * n];
        mi += iq[2 * n + 1];
    }
    mr /= DR_BURST;
    mi /= DR_BURST;
    for (int i = 0; i < Q; i++) {
        int32_t a = 0;
        int32_t b = 0;
        for (int k = 0; k < 16; k++) {
            const int j = 4 * i + k - 6;
            if (j >= 0 && j < DR_BURST) {
                a += FIR[k] * (iq[2 * j] - mr);
                b += FIR[k] * (iq[2 * j + 1] - mi);
            }
        }
        q[i] = (cf){(float)a / 128, (float)b / 128};
    }
    /* 25 samples become 24, each from a cubic through the four around it. */
    for (int i = 0; i < COUNT; i++) {
        int k = i * 25 / 24;
        const float f = (float)(i * 25 % 24) / 24;
        if (k < 1) {
            k = 1;
        } else if (k > Q - 3) {
            k = Q - 3;
        }
        const float w0 = -f * (f - 1) * (f - 2) / 6;
        const float w1 = (f + 1) * (f - 1) * (f - 2) / 2;
        const float w2 = -(f + 1) * f * (f - 2) / 2;
        const float w3 = (f + 1) * f * (f - 1) / 6;
        const cf *p = q + k - 1;
        s_x[i].re = w0 * p[0].re + w1 * p[1].re + w2 * p[2].re + w3 * p[3].re;
        s_x[i].im = w0 * p[0].im + w1 * p[1].im + w2 * p[2].im + w3 * p[3].im;
    }
    for (int i = 0; i < COUNT / BLOCK; i++) {
        float p = 0;
        for (int k = 0; k < BLOCK; k++) {
            p += mag2(s_x[BLOCK * i + k]);
        }
        s_power[i + 1] = s_power[i] + p;
    }
}
/* The mean power of n samples from `at` on, give or take a block. */
static float power(int at, int n)
{
    return (s_power[(at + n) / BLOCK] - s_power[at / BLOCK]) / (float)n;
}

/* The fraction of a carrier the signal is off by, in turns a symbol: every
 * prefix is its symbol's end again. */
static float offset(int n)
{
    static cf at[LONG + PREFIX];
    const int width = n * PREFIX / LONG - 1;
    const int period = n + n * PREFIX / LONG;
    memset(at, 0, sizeof at);
    for (int i = 0, k = 0; i + n < COUNT; i++) {
        const cf c = mulc(s_x[i + n], s_x[i]);
        at[k].re += c.re;
        at[k].im += c.im;
        k = k + 1 < period ? k + 1 : 0;
    }
    cf run = {0, 0};
    cf best = {0, 0};
    for (int i = 0; i < period + width; i++) {
        run.re += at[i % period].re;
        run.im += at[i % period].im;
        if (i >= width) {
            run.re -= at[i - width].re;
            run.im -= at[i - width].im;
        }
        best = mag2(run) > mag2(best) ? run : best;
    }
    return atan2f(best.im, best.re) / (2 * DR_PI);
}

/* An impulse and its echoes are a tone too, a slow one: no root under this. */
#define SLOW (9 / 256.f)

/* The top of the tone d, in *turn_a_step its frequency, 0..1. */
static float purity(cf *d, int n, float *turn_a_step)
{
    int top = 0;
    float best = 0;
    dr_fft(d, LONG);
    for (int k = (int)(SLOW * LONG); k <= LONG - (int)(SLOW * LONG); k++) {
        const float m = mag2(d[k]);
        if (m > best) {
            best = m;
            top = k;
        }
    }
    const float a = sqrtf(mag2(d[top - 1]));
    const float b = sqrtf(best);
    const float c = sqrtf(mag2(d[top + 1]));
    if (a > b || c > b || b <= 0) {
        return 0; /* the skirt of a slower one */
    }
    /* Between two bins: where, and what is lost there. */
    float side = a > c ? -a / (a + b) : c / (b + c);
    if (n < USED - 1) {
        const float bend = a - 2 * b + c;
        side = bend < -1e-9f ? .5f * (a - c) / bend : 0;
    }
    *turn_a_step = ((float)top + side) / LONG;
    const float x = fabsf(side) * (float)n / LONG * DR_PI;
    const float all = b / (float)n * (x > .01f ? x / sinf(x) : 1);
    return all < 1 ? all : 1;
}

/* How much the n samples at `at` are a Zadoff-Chu symbol, of any root. The
 * phase of one bends evenly over its carriers: from each to the next it turns
 * by a step, and the steps make one tone. How the step itself grows tells
 * cheaply if there may be one, and a transform how pure it is. */
static float zadoff(int at, int n, const cf *back, float *root)
{
    static cf x[LONG];
    static cf d[LONG];
    const int used = USED * n / LONG;
    for (int i = 0; i < n; i++) {
        x[i] = mul(s_x[at + i], back[i]);
    }
    dr_fft(x, n);
    cf was = {0, 0};
    cf bend = {0, 0};
    for (int k = 0; k < used; k++) {
        cf v = x[(k - used / 2) & (n - 1)];
        const float m = 1 / (sqrtf(mag2(v)) + 1e-9f);
        v = (cf){v.re * m, v.im * m};
        d[k] = k ? mulc(v, was) : (cf){0, 0};
        if (k > 1) {
            const cf b = mulc(d[k], d[k - 1]);
            bend.re += b.re;
            bend.im += b.im;
        }
        was = v;
    }
    const float least = (n == LONG ? .2f : .28f) * (float)(used - 2);
    if (mag2(bend) < least * least || fabsf(atan2f(bend.im, bend.re)) < 2 * DR_PI * SLOW) {
        return 0;
    }
    memset(d + used, 0, (size_t)(LONG - used) * sizeof *d);
    return purity(d, used - 1, root);
}

static void look(int n, dr_link_t *l)
{
    static cf back[LONG];
    const float turns = offset(n);
    const float mean = power(0, COUNT);
    const int step = STEP * n / LONG;
    for (int i = 0; i < n; i++) {
        back[i] = turn(-(double)(turns * (float)i / (float)n));
    }
    for (int at = 0; at + n <= COUNT; at += step) {
        const float p = power(at, n);
        float root = 0;
        if (p < .1f * mean) {
            continue;
        }
        const float z = zadoff(at, n, back, &root);
        if (z > l->likeness) {
            l->likeness = z;
            l->root = root;
            l->carriers_khz = n == LONG ? 15 : 30;
            l->peak = sqrtf(p);
        }
    }
}

void dr_link_find(const int16_t *iq, float quiet, dr_link_t *l)
{
    float peak = 0;
    centre(iq);
    for (int at = 0; at + LONG / 2 <= COUNT; at += LONG / 4) {
        const float p = power(at, LONG / 2);
        peak = p > peak ? p : peak;
    }
    *l = (dr_link_t){.level = sqrtf(power(0, COUNT)), .peak = sqrtf(peak)};
    if (l->peak < 1.6f * quiet) { /* 2 dB over the noise; a link needs 3 */
        return;
    }
    look(LONG, l);
    look(LONG / 2, l);
}
