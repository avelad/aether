#include "dr_dsp.h"

#include <stdbool.h>
#include <string.h>

static cf s_w[DR_FFT_MAX / 2];

static void twiddles(void)
{
    static bool ready;
    if (ready) {
        return;
    }
    for (int i = 0; i < DR_FFT_MAX / 2; i++) {
        s_w[i] = turn(-(double)i / DR_FFT_MAX);
    }
    ready = true;
}

/* Two radix-2 stages at once: half the passes over memory. */
static void radix4(cf *x, int n, int len)
{
    const int q = len / 4;
    const int step = DR_FFT_MAX / len;
    for (int s = 0; s < n; s += len) {
        cf *a = x + s;
        for (int k = 0; k < q; k++) {
            const cf w1 = s_w[k * step];
            const cf w2 = s_w[2 * k * step];
            const cf b = mul(a[k + q], w2);
            const cf c = mul(a[k + 2 * q], w1);
            const cf d = mul(mul(a[k + 3 * q], w2), w1);
            const cf p = {a[k].re + b.re, a[k].im + b.im};
            const cf m = {a[k].re - b.re, a[k].im - b.im};
            const cf u = {c.re + d.re, c.im + d.im};
            const cf v = {c.im - d.im, d.re - c.re}; /* -i (c - d) */
            a[k] = (cf){p.re + u.re, p.im + u.im};
            a[k + 2 * q] = (cf){p.re - u.re, p.im - u.im};
            a[k + q] = (cf){m.re + v.re, m.im + v.im};
            a[k + 3 * q] = (cf){m.re - v.re, m.im - v.im};
        }
    }
}

void dr_fft(cf *x, int n)
{
    twiddles();
    for (int i = 1, j = 0; i < n; i++) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) {
            j ^= bit;
        }
        j ^= bit;
        if (i < j) {
            const cf t = x[i];
            x[i] = x[j];
            x[j] = t;
        }
    }
    int len = 1;
    int odd = 0;
    for (int m = n; m > 1; m >>= 1) {
        odd ^= 1;
    }
    if (odd) {
        for (int i = 0; i < n; i += 2) {
            const cf a = x[i];
            const cf b = x[i + 1];
            x[i] = (cf){a.re + b.re, a.im + b.im};
            x[i + 1] = (cf){a.re - b.re, a.im - b.im};
        }
        len = 2;
    }
    for (len *= 4; len <= n; len *= 4) {
        radix4(x, n, len);
    }
}

int dr_from20(const int16_t *in, int n, int16_t *out, int cap)
{
    /* A sinc through eight samples, Kaiser's window (beta 5), for the four
     * places an output falls between two inputs; each sums 1 << 14. */
    static const int16_t H[4][8] = {
        {0, 0, 0, 16384, 0, 0, 0, 0},
        {-190, 764, -2363, 14638, 4547, -1349, 406, -69},
        {-170, 797, -2516, 10081, 10081, -2516, 797, -170},
        {-69, 406, -1349, 4547, 14638, -2363, 764, -190},
    };
    int32_t mr = 0;
    int32_t mi = 0;
    for (int i = 0; i < n; i++) {
        mr += in[2 * i];
        mi += in[2 * i + 1];
    }
    mr = n ? mr / n : 0;
    mi = n ? mi / n : 0;
    const int got = 4 * n / 5 < cap ? 4 * n / 5 : cap;
    for (int m = 0; m < got; m++) {
        const int at = 5 * m / 4 - 3;
        const int16_t *h = H[5 * m % 4];
        int32_t re = 1 << 13;
        int32_t im = 1 << 13;
        for (int k = 0; k < 8; k++) {
            if (at + k >= 0 && at + k < n) {
                re += h[k] * (in[2 * (at + k)] - mr);
                im += h[k] * (in[2 * (at + k) + 1] - mi);
            }
        }
        out[2 * m] = (int16_t)(re >> 14);
        out[2 * m + 1] = (int16_t)(im >> 14);
    }
    memset(out + 2 * got, 0, sizeof *out * 2 * (size_t)(cap - got));
    return got;
}
