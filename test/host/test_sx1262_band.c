/*
 * Host test for sx1262_band: carriers and FSK frames from theory, limited to one
 * bit and put on two pins as the SX1262 does behind its 467 kHz filter
 * (jeffersonpimenta/sx1262-re), photographed by the P4's clock. What comes out
 * has to be at the frequency that went in, and the FSK slicer has to give back
 * the pulse list the signal was made from.
 */
#include "sx1262_band.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fsk_slicer.h"

#define PI2 6.283185307179586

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

static unsigned long long rng = 0x2545F4914F6CDD1Dull;
static double uniform(void)
{
    rng = rng * 6364136223846793005ull + 1442695040888963407ull;
    return ((double)(rng >> 11) + 0.5) / 9007199254740992.0;
}
static double gauss(void)
{
    return sqrt(-2.0 * log(uniform())) * cos(PI2 * uniform());
}

/* ---- the chip and the pins ---- */

enum { SIGN_HZ = 1000000, TAPS = 33, BLOCK = 640 };
static sx_band_t band;
static double hist_i[TAPS], hist_q[TAPS], shape[TAPS];
static int hist_at;
static uint64_t photo;
static uint8_t block[BLOCK];
static size_t fill;
static bool gap;
static bool whole;
static int8_t out[2 * BLOCK / SX_BAND_BYTES];
static void (*take)(const int8_t *iq, uint32_t pairs);

static void chip_start(void (*to)(const int8_t *, uint32_t))
{
    sx_band_init(&band);
    memset(hist_i, 0, sizeof hist_i);
    memset(hist_q, 0, sizeof hist_q);
    for (int k = 0; k < TAPS; k++) {
        const double m = k - (TAPS - 1) / 2;
        const double fc = 467000.0 / 2 / SIGN_HZ;
        shape[k] = (0.54 - 0.46 * cos(PI2 * k / (TAPS - 1))) * (m == 0 ? 2 * fc : sin(PI2 * fc * m) / (M_PI * m));
    }
    photo = 0;
    fill = 0;
    hist_at = 0;
    gap = false;
    whole = true;
    take = to;
}

/* One sample of the baseband, 1 us: I and Q as they reach the chip's filter. */
static void chip(double i, double q)
{
    hist_i[hist_at] = i;
    hist_q[hist_at] = q;
    hist_at = (hist_at + 1) % TAPS;
    double fi = 0;
    double fq = 0;
    for (int k = 0; k < TAPS; k++) {
        fi += shape[k] * hist_i[(hist_at + k) % TAPS];
        fq += shape[k] * hist_q[(hist_at + k) % TAPS];
    }
    for (int j = 0; j < 10; j++, photo++) {
        /* The chip's crystal 6.5 ppm high, and MISO 8 ns behind BUSY. */
        const double c = (double)photo * 1.6 * (1 + 6.5e-6);
        const double late = c - 0.13;
        const bool high = gap ? (photo & 128) != 0 : c - floor(c) < 0.5;
        const bool miso = gap ? uniform() > 0.5 : (late - floor(late) < 0.5 ? fi : fq) > 0;
        block[fill / 4] = (uint8_t)((fill & 3 ? block[fill / 4] : 0) |
                                    (unsigned)((high ? 2u : 0u) | (miso ? 1u : 0u)) << (2 * (fill & 3)));
        if (++fill == 4 * BLOCK) {
            fill = 0;
            whole = sx_band_block(&band, block, BLOCK, out) && whole;
            take(out, BLOCK / SX_BAND_BYTES);
        }
    }
}

/* Noise power fills 250 kHz, as in test_fsk_slicer.c. */
static double phase, sigma;
static void air(double us, double hz, double a)
{
    for (int n = (int)lrint(us); n > 0; n--) {
        phase += PI2 * (hz - SX_BAND_OFFSET) / SIGN_HZ;
        chip(a * cos(phase) + sigma * gauss(), a * sin(phase) + sigma * gauss());
    }
}
static void noise_db(double snr)
{
    sigma = sqrt(pow(10.0, -snr / 10.0) * SIGN_HZ / 250000.0 / 2);
}

/* ---- carriers ---- */

enum { KEEP = 8192 };
static double kept[KEEP][2];
static uint32_t kept_n;
static void keep(const int8_t *iq, uint32_t pairs)
{
    for (uint32_t n = 0; n < pairs && kept_n < KEEP; n++, kept_n++) {
        kept[kept_n][0] = iq[2 * n];
        kept[kept_n][1] = iq[2 * n + 1];
    }
}
/* Amplitude at `hz`, over 4096 samples with a Hann window. */
static double at(double hz)
{
    double re = 0;
    double im = 0;
    for (int n = 0; n < 4096; n++) {
        const double w = 1 - cos(PI2 * n / 4096);
        const double c = cos(PI2 * hz * n / 250000);
        const double s = -sin(PI2 * hz * n / 250000);
        re += w * (kept[n + 64][0] * c - kept[n + 64][1] * s);
        im += w * (kept[n + 64][0] * s + kept[n + 64][1] * c);
    }
    return sqrt(re * re + im * im) / 4096;
}
static void carrier(double hz, double snr)
{
    kept_n = 0;
    chip_start(keep);
    noise_db(snr);
    while (kept_n < 4096 + 64) {
        air(256, hz, 1);
    }
}
static double db(double a, double b)
{
    return 20 * log10(a / b);
}

static void carriers(void)
{
    /* 61.03515625 Hz to a bin: these sit on bins. */
    const double tones[] = {0, 9765.625, -29296.875, 48828.125, -48828.125, 97656.25, -97656.25};
    for (size_t k = 0; k < sizeof tones / sizeof *tones; k++) {
        const double f = tones[k];
        carrier(f, 40);
        const double a = at(f);
        double ghost = 0;
        double ghost_hz = 0;
        for (double x = -100000; x <= 100000; x += 61.03515625 * 4) {
            if (fabs(x - f) > 1000 && at(x) > ghost) {
                ghost = at(x);
                ghost_hz = x;
            }
        }
        printf("carrier %+6.0f Hz: %.1f, strongest other %.1f dB at %+.0f\n", f, a, db(ghost, a), ghost_hz);
        CHECK(fabs(db(a, 90)) < 1.0, "a clean carrier is %.1f", a);
        CHECK(db(ghost, a) < (fabs(f) < 50000 ? -15 : -12), "a ghost of %.1f dB", db(ghost, a));
        CHECK(whole, "a clock taken for a gap");
    }
    /* A weak one: half a decibel over nothing in 250 kHz still stands out. */
    carrier(20019.53125, 0);
    printf("level with the noise in 250 kHz: %.1f dB under a clean one\n", -db(at(20019.53125), 90));
    CHECK(db(at(20019.53125), 90) > -7, "a weak carrier is gone");
}

/* ---- FSK frames ---- */

enum { RUNS = 60000 };
static int32_t got[RUNS];
static uint32_t got_n;
static fsk_slicer_t slicer;
static void on_run(int32_t us, void *ctx)
{
    (void)ctx;
    if (got_n < RUNS) {
        got[got_n++] = us;
    }
}
static void slice(const int8_t *iq, uint32_t pairs)
{
    fsk_slicer_feed(&slicer, iq, pairs);
}
static bool heard(const int32_t *runs, uint32_t n, int32_t tol)
{
    for (uint32_t from = 0; from + n <= got_n; from++) {
        uint32_t i = 0;
        for (; i < n; i++) {
            const int32_t g = got[from + i];
            if ((g > 0) != (runs[i] > 0) || (i && i + 1 < n && abs(g - runs[i]) > tol)) {
                break;
            }
        }
        if (i == n) {
            return true;
        }
    }
    return false;
}

typedef struct {
    const char *name;
    uint32_t nominal;
    double dev, offset, snr;
    int32_t half, tol;
    uint32_t want; /* of 20 frames */
} case_t;
static const case_t CASES[] = {
    {"FM476", 47607, 47607, 0, 15, 200, 24, 20},
    {"FM476, 15 kHz up", 47607, 47607, 15000, 15, 200, 24, 20},
    {"FM476, 15 kHz down", 47607, 47607, -15000, 15, 200, 24, 20},
    {"FM476, strong", 47607, 47607, 5000, 40, 200, 24, 20},
    {"tyre 40 kHz, 50 us", 40000, 40000, 0, 15, 50, 20, 20},
    {"tyre 40 kHz, 50 us, 20 kHz up", 40000, 40000, 20000, 15, 50, 20, 20},
    {"tyre 40 kHz, 50 us, strong", 40000, 40000, -20000, 40, 50, 20, 20},
    {"FM238", 2380, 2380, 0, 15, 250, 48, 20},
    {"FM238, 9 kHz up", 2380, 2380, 9000, 15, 250, 48, 20},
    {"FM238, strong", 2380, 2380, -9000, 40, 250, 48, 20},
};

static void frames(void)
{
    for (size_t c = 0; c < sizeof CASES / sizeof *CASES; c++) {
        const case_t *k = &CASES[c];
        uint32_t ok = 0;
        for (int f = 0; f < 20; f++) {
            got_n = 0;
            fsk_slicer_init(&slicer, k->nominal, on_run, NULL);
            chip_start(slice);
            noise_db(k->snr);
            air(8000, 0, 0);
            for (int i = 0; i < 8; i++) {
                air(k->half, k->offset + k->dev, 1);
                air(k->half, k->offset - k->dev, 1);
            }
            int32_t runs[256];
            uint32_t n = 0;
            for (int b = 0; b < 60; b++) {
                const bool bit = uniform() > 0.5;
                for (int h = 0; h < 2; h++) {
                    const bool up = h ? !bit : bit;
                    const int32_t us = up ? k->half : -k->half;
                    air(k->half, k->offset + (up ? k->dev : -k->dev), 1);
                    if (n && (runs[n - 1] > 0) == up) {
                        runs[n - 1] += us;
                    } else {
                        runs[n++] = us;
                    }
                }
            }
            air(25000, 0, 0);
            /* The ends run into the preamble and the quiet. */
            ok += heard(runs + 1, n - 2, k->tol);
        }
        printf("%-32s SNR %2.0f dB: %u/20\n", k->name, k->snr, ok);
        CHECK(ok >= k->want, "%s: %u of 20", k->name, ok);
    }
}

int main(void)
{
    carriers();
    frames();

    /* A register read in the middle is told. */
    chip_start(keep);
    noise_db(40);
    air(2000, 0, 1);
    CHECK(whole, "a gap before the gap");
    gap = true;
    air(200, 0, 1);
    gap = false;
    air(2000, 0, 1);
    CHECK(!whole, "a register read went unnoticed");

    printf("sx1262_band: %s\n", fails ? "FAILED" : "OK");
    return fails != 0;
}
