/*
 * Host test for sx1262_sign: an FM carrier from theory, limited to one bit and
 * put on two pins as the SX1262 does (jeffersonpimenta/sx1262-re: I while the
 * 16 MHz clock is high, Q while it is low), photographed by the P4's clock.
 * The expected output follows from board_walkie.h's units.
 */
#include "sx1262_sign.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c, ...)                                   \
    do {                                                \
        if (!(c)) {                                     \
            printf("FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                        \
            printf("\n");                               \
            fails++;                                    \
        }                                               \
    } while (0)

enum { SECONDS = 2, SIGNS = SX_SIGN_RATE * SECONDS, AUDIO = 15625 * SECONDS };

static uint32_t s_seed = 1;
static double uniform(void)
{
    s_seed = s_seed * 1664525u + 1013904223u;
    return ((double)(s_seed >> 8) + 0.5) / 16777216.0;
}
static double gauss(void)
{
    return sqrt(-2 * log(uniform())) * cos(2 * M_PI * uniform());
}

/* The chip's filter, 58.6 kHz wide, on white noise at 1 MS/s would be the long
 * way round; a 33-tap low-pass at the sign rate shapes it as well. */
typedef struct {
    double re[33], im[33], h[33];
    int at;
} shape_t;
static void shape_init(shape_t *f)
{
    memset(f, 0, sizeof *f);
    for (int k = 0; k < 33; k++) {
        const double m = k - 16;
        const double w = 0.54 - 0.46 * cos(2 * M_PI * k / 32);
        const double fc = SX_SIGN_FILTER_HZ / 2.0 / SX_SIGN_RATE;
        f->h[k] = w * (k == 16 ? 2 * fc : sin(2 * M_PI * fc * m) / (M_PI * m));
    }
}
static void shape(shape_t *f, double *re, double *im)
{
    f->re[f->at] = *re;
    f->im[f->at] = *im;
    f->at = (f->at + 1) % 33;
    *re = *im = 0;
    for (int k = 0; k < 33; k++) {
        *re += f->h[k] * f->re[(f->at + k) % 33];
        *im += f->h[k] * f->im[(f->at + k) % 33];
    }
}

typedef struct {
    double amp;                 /* of our carrier; 0 for none */
    double off;                 /* Hz from the channel */
    double noise;               /* dB in 12.5 kHz under a carrier of 1 */
    double other, other_hz;     /* a second carrier: amplitude, Hz from the channel */
    int gap_every;              /* signs between register reads, 0 for none */
} air_t;

/* Runs it and returns the samples; *share gets the mean power. */
static size_t run(const air_t *a, int16_t *audio, double *share)
{
    static sx_sign_t s;
    sx_sign_init(&s);
    shape_t f;
    shape_init(&f);
    const double sigma = sqrt(pow(10, -a->noise / 10) * SX_SIGN_RATE / 12500.0 / 2);
    double ph = 0;
    double ph2 = 0;
    uint64_t photo = 0;
    uint8_t block[640];
    size_t fill = 0;
    size_t n = 0;
    double sum = 0;
    int looks = 0;
    for (int k = 0; k < SIGNS; k++) {
        const double t = (double)k / SX_SIGN_RATE;
        const double dev = 1500 * sin(2 * M_PI * 1000 * t) + 300 * sin(2 * M_PI * 67 * t);
        ph += 2 * M_PI * (a->off + dev - SX_SIGN_OFFSET) / SX_SIGN_RATE;
        ph2 += 2 * M_PI * (a->other_hz - SX_SIGN_OFFSET) / SX_SIGN_RATE;
        double i = a->amp * cos(ph) + a->other * cos(ph2) + sigma * gauss();
        double q = a->amp * sin(ph) + a->other * sin(ph2) + sigma * gauss();
        shape(&f, &i, &q);
        const bool gap = a->gap_every && k % a->gap_every < 32;      /* 256 us */
        for (int b = 0; b < SX_SIGN_BYTES; b++) {
            unsigned byte = 0;
            for (int j = 0; j < 4; j++, photo++) {
                /* The chip's crystal 6.5 ppm high, and MISO 8 ns behind BUSY. */
                const double c = (double)photo * 16e6 * (1 + 6.5e-6) / SX_SIGN_PHOTOS;
                const double late = c - 0.13;
                const bool high = gap ? (k & 16) != 0 : c - floor(c) < 0.5;
                const bool miso = gap ? uniform() > 0.5 : (late - floor(late) < 0.5 ? i : q) > 0;
                byte |= (unsigned)((high ? 2u : 0u) | (miso ? 1u : 0u)) << (2 * j);
            }
            block[fill++] = (uint8_t)byte;
        }
        if (fill == sizeof block) {
            fill = 0;
            n += sx_sign_block(&s, block, sizeof block, audio + n, (size_t)AUDIO + 64 - n);
            const float p = sx_sign_power(&s);
            if (k > SX_SIGN_RATE / 10) {
                sum += p;
                looks++;
            }
        }
    }
    *share = sum / looks;
    return n;
}

static double amp_at(const int16_t *x, size_t n, double f)
{
    double re = 0;
    double im = 0;
    for (size_t i = 0; i < n; i++) {
        re += x[i] * cos(2 * M_PI * f * (double)i / 15625);
        im += x[i] * sin(2 * M_PI * f * (double)i / 15625);
    }
    return 2 * sqrt(re * re + im * im) / (double)n / 65536 * 31250;
}

/* The 1 kHz tone against everything else from 300 to 3400 Hz, de-emphasised. */
static double sinad(const int16_t *x, size_t n)
{
    enum { N = 3125 };          /* 5 Hz a bin: both tones and the gaps on bins */
    double tone = 0;
    double rest = 0;
    for (size_t at = 0; at + N <= n; at += N) {
        for (int b = 60; b <= 680; b++) {
            double re = 0;
            double im = 0;
            const double w = 2 * M_PI * b / N;
            const double c = cos(w);
            const double s = sin(w);
            double cr = 1;
            double ci = 0;
            for (int i = 0; i < N; i++) {
                const double v = x[at + (size_t)i] * (1 - cos(2 * M_PI * i / N));
                re += v * cr;
                im += v * ci;
                const double r = cr * c - ci * s;
                ci = cr * s + ci * c;
                cr = r;
            }
            const double p = (re * re + im * im) / (1 + pow(b * 5 / 300.0, 2));
            if (b >= 198 && b <= 202) {
                tone += p;
            } else {
                rest += p;
            }
        }
    }
    return 10 * log10(tone / rest);
}

int main(void)
{
    int16_t *x = malloc(sizeof(int16_t) * (AUDIO + 64));
    double clean, share;

    size_t n = run(&(air_t){.amp = 1, .noise = 50}, x, &clean);
    const int16_t *m = x + 15625 / 2;
    const size_t len = 15625;
    CHECK(n + 20 >= AUDIO && n <= AUDIO, "rate: %zu samples", n);
    const double v = amp_at(m, len, 1000);
    const double c = amp_at(m, len, 67);
    double db = sinad(m, len);
    printf("sx1262 sign: 1 kHz %.0f Hz, 67 Hz %.0f Hz, SINAD %.1f dB, share %.2f\n", v, c, db, clean);
    CHECK(fabs(v - 1500) < 120, "voice deviation %.0f", v);     /* [1 2 1] and the filter take a little */
    CHECK(fabs(c - 300) < 10, "tone deviation %.0f", c);
    CHECK(db > 24, "SINAD %.1f", db);
    CHECK(clean > 0.75 && clean < 1.1, "a clean carrier's share %.2f", clean);

    /* The sign of the deviation: a carrier above the channel reads above 0. */
    n = run(&(air_t){.amp = 1, .noise = 50, .off = 1500}, x, &share);
    double mean = 0;
    for (size_t i = 0; i < len; i++) {
        mean += m[i] / (double)len / 65536 * 31250;
    }
    printf("sx1262 sign: 1500 Hz off reads %.0f Hz, SINAD %.1f dB\n", mean, sinad(m, len));
    CHECK(fabs(mean - 1500) < 60, "offset %.0f", mean);
    CHECK(sinad(m, len) > 22, "SINAD off the channel");

    run(&(air_t){.amp = 1, .noise = 15}, x, &share);
    db = sinad(m, len);
    printf("sx1262 sign: 15 dB over the noise: SINAD %.1f dB, share %.2f\n", db, share);
    CHECK(db > 14, "SINAD at 15 dB: %.1f", db);

    double none;
    run(&(air_t){.noise = 0}, x, &none);
    double weak;
    run(&(air_t){.amp = 1, .noise = 3}, x, &weak);
    double taken;
    run(&(air_t){.amp = 1, .noise = 30, .other = 10, .other_hz = 12500}, x, &taken);
    printf("sx1262 sign: share of noise %.2f, at 3 dB %.2f, under a neighbour 20 dB stronger %.2f\n", none, weak,
        taken);
    CHECK(none < 0.25 && weak > none + 0.1, "noise %.2f, weak %.2f", none, weak);
    CHECK(taken < none, "a neighbour that takes the channel: %.2f", taken);

    /* Register reads twice a second: no sample lost and hardly heard. */
    n = run(&(air_t){.amp = 1, .noise = 50, .gap_every = SX_SIGN_RATE / 2}, x, &share);
    db = sinad(m, len);
    printf("sx1262 sign: with register reads: %zu samples, SINAD %.1f dB\n", n, db);
    CHECK(n + 20 >= AUDIO && n <= AUDIO, "samples kept: %zu", n);
    CHECK(db > 20, "SINAD with reads %.1f", db);

    free(x);
    if (fails) {
        printf("%d failures\n", fails);
        return 1;
    }
    printf("sx1262_sign: OK\n");
    return 0;
}
