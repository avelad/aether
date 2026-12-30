/* The P4's FSK slicer (components/board/fsk_slicer.c) on baseband built here
 * from a pulse list, with noise and a transmitter off frequency: the runs must
 * come back as that list. The expectation is the list the signal was made
 * from, not anything the slicer produced. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fsk_slicer.h"

#define PI2 6.283185307179586

static int failures;
#define CHECK(c, ...)                                   \
    do {                                                \
        if (!(c)) {                                     \
            failures++;                                 \
            printf("FAIL %s:%d: ", __FILE__, __LINE__); \
            printf(__VA_ARGS__);                        \
            printf("\n");                               \
        }                                               \
    } while (0)

/* Deterministic Gaussian noise (Box-Muller over a 64-bit LCG). */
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

#define RUNS_MAX 60000
static int32_t got[RUNS_MAX];
static uint32_t got_n;
static void on_run(int32_t us, void *ctx)
{
    (void)ctx;
    if (got_n < RUNS_MAX) {
        got[got_n++] = us;
    }
}

/* The signal: amplitude, noise per component, and a phase that never jumps. */
static fsk_slicer_t sl;
static double amp, sigma, phase, t_us;
static double sample_at;
static void tone(double us, double hz, double a)
{
    t_us += us;
    int8_t iq[2];
    for (; sample_at < t_us; sample_at += 4.0) {
        phase += PI2 * hz / 250000.0;
        const double i = a * cos(phase) + sigma * gauss();
        const double q = a * sin(phase) + sigma * gauss();
        iq[0] = (int8_t)lrint(fmax(-128, fmin(127, i)));
        iq[1] = (int8_t)lrint(fmax(-128, fmin(127, q)));
        fsk_slicer_feed(&sl, iq, 1);
    }
}

/* Noise power fills the 250 kHz the samples carry. */
static void begin(uint32_t nominal, double snr_db)
{
    amp = 40.0;
    sigma = amp / sqrt(2.0 * pow(10.0, snr_db / 10.0));
    phase = t_us = sample_at = 0;
    got_n = 0;
    fsk_slicer_init(&sl, nominal, on_run, NULL);
    tone(30000, 0, 0);
}

static void play(const int32_t *runs, uint32_t n, double dev, double offset)
{
    for (uint32_t i = 0; i < n; i++) {
        tone(abs(runs[i]), offset + (runs[i] > 0 ? dev : -dev), amp);
    }
}

/* `runs` somewhere in what came out, each within `tol` us (the first and the
 * last not timed: the carrier itself starts and ends them). */
static bool heard(const int32_t *runs, uint32_t n, int32_t tol)
{
    for (uint32_t at = 0; at + n <= got_n; at++) {
        uint32_t i = 0;
        for (; i < n; i++) {
            const int32_t g = got[at + i];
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

/* Bits as Manchester half bits of `half` us, equal neighbours joined; from the
 * lower tone to the upper one, so both ends are transitions. */
static uint32_t manchester(int32_t *out, uint32_t bits, int32_t half)
{
    uint32_t n = 0;
    int last = 0;
    for (uint32_t b = 0; b < 2u * bits; b++) {
        static int bit;
        if (!(b & 1u)) {
            bit = uniform() > 0.5;
        }
        const int lvl = (b & 1u) ? !bit : bit;
        if (n && lvl == last) {
            out[n - 1] += lvl ? half : -half;
        } else {
            out[n++] = lvl ? half : -half;
        }
        last = lvl;
    }
    return n;
}

typedef struct {
    const char *name;
    uint32_t nominal;
    double dev, offset, snr;
    int32_t half, tol;
    uint32_t want; /* of 50 frames */
} case_t;

static const case_t CASES[] = {
    {"FM476", 47607, 47607, 0, 15, 200, 24, 50},
    {"FM476, 15 kHz up", 47607, 47607, 15000, 15, 200, 24, 50},
    {"FM476, 15 kHz down", 47607, 47607, -15000, 15, 200, 24, 50},
    {"tyre 40 kHz, 50 us", 40000, 40000, 0, 15, 50, 20, 50},
    {"tyre 40 kHz, 50 us, 20 kHz up", 40000, 40000, 20000, 15, 50, 20, 50},
    {"tyre 20 kHz, 50 us", 40000, 20000, 5000, 18, 50, 20, 49},
    {"tyre 55 kHz, 50 us, 15 kHz down", 40000, 55000, -15000, 15, 50, 20, 50},
    {"FM238", 2380, 2380, 0, 15, 250, 48, 50},
    {"FM238, 9 kHz up", 2380, 2380, 9000, 15, 250, 48, 50},
    {"FM238, 17 kHz down", 2380, 2380, -17000, 15, 250, 48, 50},
};

int main(void)
{
    static int32_t runs[512];
    for (size_t c = 0; c < sizeof CASES / sizeof *CASES; c++) {
        const case_t *k = &CASES[c];
        uint32_t ok = 0;
        int extra = 0; /* highs that were not sent: noise at the frame's ends */
        for (int f = 0; f < 50; f++) {
            begin(k->nominal, k->snr);
            const uint32_t n = manchester(runs, 80, k->half);
            /* A preamble: the frame is what follows it. */
            for (int i = 0; i < 8; i++) {
                tone(k->half, k->offset + k->dev, amp);
                tone(k->half, k->offset - k->dev, amp);
            }
            play(runs, n, k->dev, k->offset);
            tone(30000, 0, 0);
            ok += heard(runs, n, k->tol);
            extra -= 8;
            for (uint32_t i = 0; i < n; i++) {
                extra -= runs[i] > 0;
            }
            for (uint32_t i = 0; i < got_n; i++) {
                extra += got[i] > 0;
            }
        }
        printf("%-34s SNR %2.0f dB: %u/50, %.1f stray highs a frame\n", k->name, k->snr, ok, extra / 50.0);
        CHECK(extra <= 150, "%s: %d stray highs in 50 frames", k->name, extra);
        CHECK(ok >= k->want, "%s: %u of 50", k->name, ok);
    }

    /* Noise alone: hardly a run, and quiet stretches that end frames. */
    for (int m = 0; m < 2; m++) {
        begin(m ? 2380 : 47607, 15);
        tone(10e6, 0, 0);
        uint32_t highs = 0;
        for (uint32_t i = 0; i < got_n; i++) {
            highs += got[i] > 0;
        }
        printf("10 s of noise, %s: %u highs\n", m ? "narrow" : "wide", highs);
        CHECK(highs < 100, "%u highs of noise", highs);
        CHECK(got_n > 400, "no frame ends in the quiet: %u", got_n);
    }

    /* A long tone stays where it is: no chatter in 15 ms of either. */
    begin(47607, 15);
    const int32_t longs[] = {-400, 400, -15000, 400, -400, 15000, -400, 400};
    for (int i = 0; i < 8; i++) {
        tone(200, 47607, amp);
        tone(200, -47607, amp);
    }
    play(longs, 8, 47607, 8000);
    tone(30000, 0, 0);
    CHECK(heard(longs, 8, 24), "15 ms tones broken up");

    printf("fsk slicer: %s\n", failures ? "FAILED" : "ok");
    return failures != 0;
}
