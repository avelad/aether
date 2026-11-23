/*
 * Host test for walkie_engine. Every expected value comes from the definition
 * of the thing under test (channel plan, FM theory, the CTCSS tone list), and
 * the signals are synthesised here, not produced by the engine.
 */
#include "walkie_engine.h"
#include "fm_rx.h"   /* the LR2021's half of the receiver (components/board/pram) */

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

static uint32_t rng = 12345;
static float gauss(void)
{
    float s = 0;
    for (int i = 0; i < 12; i++) {
        rng = rng * 1664525u + 1013904223u;
        s += (float)(rng >> 8) / 16777216.0f;
    }
    return s - 6.0f;
}

/* Amplitude of the component at f in x[0..n). */
static double tone_amp(const double *x, size_t n, double fs, double f)
{
    double re = 0, im = 0;
    for (size_t i = 0; i < n; i++) {
        double a = 2 * M_PI * f * (double)i / fs;
        re += x[i] * cos(a);
        im += x[i] * sin(a);
    }
    return 2.0 * sqrt(re * re + im * im) / (double)n;
}

static void test_tables(void)
{
    /* PMR446: 446.00625 MHz + 12.5 kHz steps, 16 channels. */
    CHECK(walkie_channel_hz(1) == 446006250u, "ch1");
    CHECK(walkie_channel_hz(7) == 446081250u, "ch7");
    CHECK(walkie_channel_hz(8) == 446093750u, "ch8");
    CHECK(walkie_channel_hz(16) == 446193750u, "ch16");
    CHECK(walkie_channel_hz(0) == 0 && walkie_channel_hz(17) == 0, "range");

    CHECK(walkie_ctcss_dhz(1) == 670, "tone 1 is 67.0");
    CHECK(walkie_ctcss_dhz(12) == 1000, "tone 12 is 100.0");
    CHECK(walkie_ctcss_dhz(38) == 2503, "tone 38 is 250.3");
    CHECK(walkie_ctcss_dhz(0) == 0 && walkie_ctcss_dhz(39) == 0, "tone range");
    for (int n = 2; n <= 38; n++) {
        CHECK(walkie_ctcss_dhz(n) > walkie_ctcss_dhz(n - 1), "ascending %d", n);
    }
}

static void test_tx(void)
{
    const int nbits = 200000;              /* 2 s: whole periods of 1 kHz, 100 Hz */
    const size_t nbytes = nbits / 8;
    int16_t pcm[WALKIE_AUDIO_RATE / 50];
    uint8_t *bytes = malloc(nbytes);
    double *y = malloc(sizeof(double) * nbits);

    for (int with_tone = 0; with_tone < 2; with_tone++) {
        walkie_tx_t tx;
        walkie_tx_init(&tx, with_tone ? 12 : 0);   /* 12 = 100.0 Hz */
        walkie_tx_set_gain(&tx, 1.0f);

        size_t got = 0, t = 0;
        while (got < nbytes) {
            while (walkie_tx_queued(&tx) < 640) {
                for (size_t k = 0; k < sizeof pcm / sizeof pcm[0]; k++, t++) {
                    pcm[k] = (int16_t)(0.1 * 32768 * sin(2 * M_PI * 1000.0 * (double)t / WALKIE_AUDIO_RATE));
                }
                walkie_tx_push(&tx, pcm, sizeof pcm / sizeof pcm[0]);
            }
            size_t take = nbytes - got < 100 ? nbytes - got : 100;
            walkie_tx_pull(&tx, bytes + got, take);
            got += take;
        }
        for (int i = 0; i < nbits; i++) {
            y[i] = (bytes[i / 8] >> (7 - i % 8)) & 1 ? 1.0 : -1.0;
        }

        /* Skip the filter warm-up; keep a whole number of 1 kHz periods. */
        const double *s = y + 20000;
        size_t n = 100000;
        double v = tone_amp(s, n, WALKIE_BIT_RATE, 1000.0);
        double c = tone_amp(s, n, WALKIE_BIT_RATE, 100.0);
        printf("tx tone=%d: 1 kHz %.4f, 100 Hz %.4f\n", with_tone, v, c);

        /* 0.1 at 1 kHz comes out unity gain through HPF and pre-emphasis,
         * give or take the soft limiter and the interpolator droop. */
        CHECK(fabs(v - 0.1) < 0.008, "voice level %.4f", v);
        if (with_tone) {
            CHECK(fabs(c - 0.12) < 0.01, "ctcss level %.4f", c);
        } else {
            CHECK(c < 0.01, "stray 100 Hz %.4f", c);
        }
        CHECK(tx.underruns == 0, "underruns %u", tx.underruns);
    }

    /* A 100 Hz voice component is sub-audible: the 300 Hz high-pass takes it. */
    walkie_tx_t tx;
    walkie_tx_init(&tx, 0);
    walkie_tx_set_gain(&tx, 1.0f);
    size_t got = 0, t = 0;
    while (got < nbytes) {
        while (walkie_tx_queued(&tx) < 640) {
            for (size_t k = 0; k < sizeof pcm / sizeof pcm[0]; k++, t++) {
                pcm[k] = (int16_t)(0.1 * 32768 * sin(2 * M_PI * 100.0 * (double)t / WALKIE_AUDIO_RATE));
            }
            walkie_tx_push(&tx, pcm, sizeof pcm / sizeof pcm[0]);
        }
        walkie_tx_pull(&tx, bytes + got, 100);
        got += 100;
    }
    for (int i = 0; i < nbits; i++) {
        y[i] = (bytes[i / 8] >> (7 - i % 8)) & 1 ? 1.0 : -1.0;
    }
    double low = tone_amp(y + 20000, 100000, WALKIE_BIT_RATE, 100.0);
    printf("tx 100 Hz voice -> %.4f\n", low);
    CHECK(low < 0.01, "voice below 300 Hz must be cut, got %.4f", low);

    /* A shout is clipped to 0.9 of full deviation. The worst case is a square
     * wave of that height, whose fundamental is 4/pi * 0.9 = 1.146. */
    walkie_tx_init(&tx, 0);
    walkie_tx_set_gain(&tx, 8.0f);
    got = 0;
    t = 0;
    while (got < nbytes) {
        while (walkie_tx_queued(&tx) < 640) {
            for (size_t k = 0; k < sizeof pcm / sizeof pcm[0]; k++, t++) {
                pcm[k] = (int16_t)(0.9 * 32768 * sin(2 * M_PI * 1000.0 * (double)t / WALKIE_AUDIO_RATE));
            }
            walkie_tx_push(&tx, pcm, sizeof pcm / sizeof pcm[0]);
        }
        walkie_tx_pull(&tx, bytes + got, 100);
        got += 100;
    }
    for (int i = 0; i < nbits; i++) {
        y[i] = (bytes[i / 8] >> (7 - i % 8)) & 1 ? 1.0 : -1.0;
    }
    double loud = tone_amp(y + 20000, 100000, WALKIE_BIT_RATE, 1000.0);
    printf("tx overdriven 1 kHz -> %.4f\n", loud);
    CHECK(loud < 4.0 / M_PI * 0.9 + 0.01, "limiter let %.4f through", loud);

    free(bytes);
    free(y);
}

/* An FM carrier at the radio's 125 kS/s: 1 kHz voice at 1.5 kHz deviation, an
 * optional CTCSS tone at 0.3 kHz deviation, a carrier offset, and noise. */
static size_t make_iq(int16_t *iq, size_t n, size_t *pos, double *phase, double ctcss_hz, double voice_dev,
    double amp, double noise)
{
    for (size_t k = 0; k < n; k++, (*pos)++) {
        double t = (double)*pos / WALKIE_IQ_RATE;
        double f = 1500.0;   /* carrier offset */
        f += voice_dev * sin(2 * M_PI * 1000.0 * t);
        if (ctcss_hz > 0) {
            f += 300.0 * sin(2 * M_PI * ctcss_hz * t);
        }
        *phase += 2 * M_PI * f / WALKIE_IQ_RATE;
        double i = amp * cos(*phase) + noise * gauss();
        double q = amp * sin(*phase) + noise * gauss();
        iq[2 * k] = (int16_t)fmax(-32767, fmin(32767, i));
        iq[2 * k + 1] = (int16_t)fmax(-32767, fmin(32767, q));
    }
    return n;
}

/* 0: the P4 demodulates the I/Q (walkie_rx_process); 1: the LR2021's integer
 * front half (fm_rx.h) and walkie_rx_process_fm, as the board runs them. */
static int g_chip;
/* An interferer: a carrier this far off the channel, at this amplitude,
 * frequency-modulated by a 700 Hz tone at 2 kHz. */
static double g_adj_hz, g_adj_amp;

/* The chip's path over one block, ring and power sum read the way the board does. */
static size_t chip_process(walkie_rx_t *rx, struct fm_rx *f, struct fm_ring *r, const int16_t *iq,
    size_t pairs, int16_t *out, size_t out_max)
{
    fm_block(f, r, iq, (uint32_t)pairs);
    int16_t d[512];
    size_t n = 0;
    while (r->tail != r->head && n < 512) {
        d[n++] = r->buf[r->tail++ & (FM_RING_N - 1)];
    }
    walkie_rx_add_power(rx, (double)f->pw_hi * 4294967296.0 + f->pw_lo, f->pn);
    f->pw_hi = f->pw_lo = f->pn = 0;
    return walkie_rx_process_fm(rx, d, n, out, out_max);
}

static void run_rx(double ctcss_hz, double voice_dev, double amp, double noise, double secs, int *heard,
    double *a1k, double *a_ctcss, double *pwr_db)
{
    walkie_rx_t *rx = malloc(sizeof *rx);
    walkie_rx_init(rx);
    static struct fm_rx f;
    static int16_t ring[FM_RING_N];
    struct fm_ring r = {ring, 0, 0, 0};
    memset(&f, 0, sizeof f);
    double adj_phase = 0;
    size_t total = (size_t)(secs * WALKIE_AUDIO_RATE), got = 0, pos = 0;
    double *audio = calloc(total + 4096, sizeof(double));
    int16_t iq[2 * 1250], out[256];
    double phase = 0;
    float p = 0;
    int cnt = 0;

    for (int blk = 0; got < total; blk++) {
        size_t at = pos;
        make_iq(iq, 1250, &pos, &phase, ctcss_hz, voice_dev, amp, noise);
        for (size_t k = 0; g_adj_amp > 0 && k < 1250; k++) {
            double t = (double)(at + k) / WALKIE_IQ_RATE;
            adj_phase += 2 * M_PI * (g_adj_hz + 2000.0 * sin(2 * M_PI * 700.0 * t)) / WALKIE_IQ_RATE;
            iq[2 * k] = (int16_t)fmax(-32767, fmin(32767, iq[2 * k] + g_adj_amp * cos(adj_phase)));
            iq[2 * k + 1] = (int16_t)fmax(-32767, fmin(32767, iq[2 * k + 1] + g_adj_amp * sin(adj_phase)));
        }
        size_t n =
            g_chip ? chip_process(rx, &f, &r, iq, 1250, out, 256) : walkie_rx_process(rx, iq, 1250, out, 256);
        for (size_t k = 0; k < n && got < total; k++) {
            audio[got++] = out[k];
        }
        if (blk >= 100) {
            p += walkie_rx_power_db(rx);
            cnt++;
        } else {
            (void)walkie_rx_power_db(rx);
        }
    }
    *heard = walkie_rx_ctcss_heard(rx);
    /* Last second only: filters and the tone detector have settled. */
    size_t s = total - WALKIE_AUDIO_RATE;
    *a1k = tone_amp(audio + s, WALKIE_AUDIO_RATE, WALKIE_AUDIO_RATE, 1000.0) / 32767.0;
    *a_ctcss =
        ctcss_hz > 0 ? tone_amp(audio + s, WALKIE_AUDIO_RATE, WALKIE_AUDIO_RATE, ctcss_hz) / 32767.0 : 0;
    *pwr_db = cnt ? p / cnt : -120;
    if (g_chip) {
        CHECK(r.drops == 0, "chip ring dropped %u samples", r.drops);
    }
    free(audio);
    free(rx);
}

static void test_rx(void)
{
    int heard;
    double a1k, ac, pw;

    /* FM theory: 1.5 kHz deviation against a 2.5 kHz reference is 0.6 of full
     * scale, and the de-emphasis is referenced to 1 kHz so it passes unchanged. */
    run_rx(100.0, 1500.0, 8000, 300, 3.0, &heard, &a1k, &ac, &pw);
    printf("rx 100.0 Hz: heard=%d voice=%.3f ctcss-in-audio=%.4f pwr=%.1f dBFS\n", heard, a1k, ac, pw);
    CHECK(heard == 12, "expected tone 12, heard %d", heard);
    CHECK(fabs(a1k - 0.6) < 0.05, "voice amplitude %.3f", a1k);
    CHECK(ac < 0.02, "CTCSS must not reach the speaker (%.4f)", ac);

    /* Neighbours 2.5 Hz away are told apart. */
    run_rx(97.4, 1500.0, 8000, 300, 3.0, &heard, &a1k, &ac, &pw);
    CHECK(heard == 11, "97.4 Hz is tone 11, heard %d", heard);
    run_rx(103.5, 1500.0, 8000, 300, 3.0, &heard, &a1k, &ac, &pw);
    CHECK(heard == 13, "103.5 Hz is tone 13, heard %d", heard);
    run_rx(67.0, 1500.0, 8000, 300, 3.0, &heard, &a1k, &ac, &pw);
    CHECK(heard == 1, "67.0 Hz is tone 1, heard %d", heard);
    run_rx(250.3, 1500.0, 8000, 300, 3.0, &heard, &a1k, &ac, &pw);
    CHECK(heard == 38, "250.3 Hz is tone 38, heard %d", heard);
    run_rx(141.3, 1500.0, 8000, 300, 3.0, &heard, &a1k, &ac, &pw);
    CHECK(heard == 22, "141.3 Hz is tone 22, heard %d", heard);

    /* Voice alone: no tone is reported. */
    run_rx(0, 1500.0, 8000, 300, 3.0, &heard, &a1k, &ac, &pw);
    CHECK(heard == 0, "no tone sent, heard %d", heard);
    CHECK(fabs(a1k - 0.6) < 0.05, "voice amplitude %.3f", a1k);

    /* Noise alone: nothing is reported. */
    double p_sig = pw;
    run_rx(0, 0.0, 0.0, 1500, 3.0, &heard, &a1k, &ac, &pw);
    CHECK(heard == 0, "noise only, heard %d", heard);
    printf("power: carrier %.1f dBFS, noise %.1f dBFS\n", p_sig, pw);
    CHECK(p_sig - pw > 10.0, "carrier must stand clear of noise (%.1f dB)", p_sig - pw);

    /* FM theory again: a carrier of amplitude A reads 20 log10(A / 32768) dBFS. */
    run_rx(0, 1500.0, 8000, 0, 2.0, &heard, &a1k, &ac, &pw);
    CHECK(fabs(pw - 20 * log10(8000.0 / 32768.0)) < 0.5, "carrier power %.2f dBFS", pw);

    /* The next channel (12.5 kHz up), 20 dB stronger, stays out: the voice
     * keeps its level and the interferer's 700 Hz does not get through. */
    g_adj_hz = 12500 + 1500;
    g_adj_amp = 8000;
    run_rx(0, 1500.0, 800, 0, 3.0, &heard, &a1k, &ac, &pw);
    g_adj_amp = 0;
    printf("adjacent channel +20 dB: voice=%.3f\n", a1k);
    CHECK(fabs(a1k - 0.6) < 0.05, "voice next to a strong channel %.3f", a1k);

    /* A weak signal: the voice still comes through at its level. */
    run_rx(0, 1500.0, 1000, 300, 3.0, &heard, &a1k, &ac, &pw);
    printf("rx weak (10 dB C/N in 125 kHz): voice=%.3f\n", a1k);
    CHECK(fabs(a1k - 0.6) < 0.06, "weak voice amplitude %.3f", a1k);

    /* The board's own scale: a receiver floor of ~40 LSB per component (V1,
     * gain step G10) and a carrier just above the FM threshold. The integer
     * path must keep its resolution down there. */
    run_rx(0, 1500.0, 50, 40, 3.0, &heard, &a1k, &ac, &pw);
    printf("rx at the board's floor (amp 50, noise 40): voice=%.3f\n", a1k);
    CHECK(fabs(a1k - 0.6) < 0.06, "voice at the board's floor %.3f", a1k);
}

static void test_squelch(void)
{
    walkie_squelch_t sq;
    walkie_squelch_init(&sq);
    uint32_t t = 0;

    for (int i = 0; i < 50; i++, t += 20) {
        CHECK(!walkie_squelch_update(&sq, -40.0f + (i % 3) * 0.3f, 4, t), "idle noise");
    }
    for (int i = 0; i < 5; i++, t += 20) {
        CHECK(walkie_squelch_update(&sq, -25.0f, 4, t), "carrier opens it");
    }

    /* The signal stops: it holds through the hang time, then closes. */
    CHECK(walkie_squelch_update(&sq, -40.0f, 4, t), "hang time");
    t += 10;
    CHECK(walkie_squelch_update(&sq, -40.0f, 4, t), "still hanging");
    t += 100;
    CHECK(!walkie_squelch_update(&sq, -40.0f, 4, t), "closes after the hang");

    CHECK(walkie_squelch_update(&sq, -40.0f, 0, t), "level 0 is monitor");
}

int main(void)
{
    test_tables();
    test_tx();
    g_chip = 0;
    printf("-- receiver on the P4\n");
    test_rx();
    g_chip = 1;
    printf("-- receiver on the LR2021 (fm_rx.h)\n");
    test_rx();
    test_squelch();
    if (fails) {
        printf("walkie_engine: %d FAILED\n", fails);
        return 1;
    }
    printf("walkie_engine: ok\n");
    return 0;
}
