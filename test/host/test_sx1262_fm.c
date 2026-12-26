/*
 * Host test for sx1262_fm_dsp. The receive input is the SX1262's own measured
 * filter curve (docs/apps/WALKIE.md §2), not the module's idea of it, and the
 * expected output follows from board_walkie.h's units; the transmit input is
 * a sigma-delta stream built here.
 */
#include "sx1262_fm_dsp.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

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

/* dB lost against how far above the carrier the 9.7 kHz filter is tuned:
 * measured on V1 with a steady carrier. */
static double lost(double hz)
{
    static const double at[] = {-12500, -9000, -5000, -3000, 0, 3000, 5000, 7000, 9000, 30000};
    static const double db[] = {60, 40, 6, 2.5, 0, 1.75, 6, 15.75, 40, 60};
    if (hz <= at[0]) {
        return db[0];
    }
    for (int i = 1; i < 10; i++) {
        if (hz <= at[i]) {
            return db[i - 1] + (db[i] - db[i - 1]) * (hz - at[i - 1]) / (at[i] - at[i - 1]);
        }
    }
    return 60;
}

/* The level a carrier `off` Hz away reads with the chip tuned `tuned` above. */
static float level(double dbm, double off, double tuned, double floor)
{
    return (float)(10 * log10(pow(10, (dbm - lost(tuned - off)) / 10) + pow(10, floor / 10)));
}

static int pick(double dbm, double off, double floor)
{
    float at[SX_FM_PROBES];
    for (int i = 0; i < SX_FM_PROBES; i++) {
        at[i] = level(dbm, off, SX_FM_PROBE_HZ(i), floor);
    }
    return sx_fm_pick(level(dbm, off, 0, floor), at, (float)floor);
}

static double tone_amp(const double *x, size_t n, double fs, double f)
{
    double re = 0;
    double im = 0;
    for (size_t i = 0; i < n; i++) {
        re += x[i] * cos(2 * M_PI * f * (double)i / fs);
        im += x[i] * sin(2 * M_PI * f * (double)i / fs);
    }
    return 2 * sqrt(re * re + im * im) / (double)n;
}

static void test_pick(void)
{
    /* On the edge for any carrier within the two crystals' error. */
    for (int off = -1500; off <= 1500; off += 500) {
        for (int dbm = -100; dbm <= -40; dbm += 20) {
            const int hz = pick(dbm, off, -123);
            const double l = lost(hz - off);
            CHECK(hz > 0 && l > 6 && l < 17, "%d dBm %d Hz off: tuned %d, %.1f dB lost", dbm, off, hz, l);
        }
    }
    CHECK(pick(-112, 0, -123) > 0, "a weak carrier is taken");
    CHECK(pick(-70, 12500, -123) == 0, "the channel above");
    CHECK(pick(-60, -12500, -123) == 0, "the channel below");
    const float flat[SX_FM_PROBES] = {-105, -105.4f, -104.8f, -105.2f, -105, -105.3f, -104.9f};
    CHECK(sx_fm_pick(-105, flat, -112) == 0, "noise");
    /* Read on V1 with a -75 dBm carrier on the channel above. */
    const float splatter[SX_FM_PROBES] = {-108.5f, -105.7f, -107.0f, -106.1f, -106.6f, -108.6f, -106.0f};
    CHECK(sx_fm_pick(-106.2f, splatter, -110.8f) == 0, "a neighbour's splatter");
    CHECK(sx_fm_pick(-106.2f, splatter, -127.3f) == 0, "a neighbour's splatter over a clean floor");
}

static void test_floor(void)
{
    sx_fm_floor_t f = {0};
    for (int i = 0; i < 200; i++) {
        CHECK(!sx_fm_busy(&f, -122.0f + (float)(i % 3)), "noise is quiet");
    }
    CHECK(sx_fm_busy(&f, -112), "a weak carrier");
    sx_fm_floor_t open = {0};
    CHECK(sx_fm_busy(&open, -70), "a channel in use from the start");
    int n = 0;
    while (sx_fm_busy(&f, -100) && n < 100) {
        sx_fm_rejected(&f, -100);
        n++;
    }
    CHECK(n > 3 && n < 20, "a noisy place becomes the floor (%d)", n);
}

/* 1.5 kHz of deviation at 1 kHz and 300 Hz at 67 Hz, through the filter. */
static void test_rx(void)
{
    sx_fm_rx_t rx;
    sx_fm_rx_init(&rx);
    enum { SECONDS = 3 };
    double *y = malloc(sizeof(double) * 15625 * (SECONDS + 1));
    size_t n = 0;
    const int tuned = pick(-80, 0, -123);
    for (int i = 0; i < SX_FM_RX_RATE * SECONDS; i++) {
        const double t = (double)i / SX_FM_RX_RATE;
        const double dev = 1500 * sin(2 * M_PI * 1000 * t) + 300 * sin(2 * M_PI * 67 * t);
        const double r = level(-80, dev, tuned, -123);
        int16_t out[2];
        const size_t k = sx_fm_rx(&rx, (float)(round(2 * r) / 2), out);   /* the chip reads half dB */
        for (size_t j = 0; j < k; j++) {
            y[n++] = out[j] / 65536.0 * 31250.0;
        }
    }
    CHECK(n >= 15625u * SECONDS - 2 && n <= 15625u * SECONDS + 2, "rate: %zu samples", n);
    const double v = tone_amp(y + 15625, 15625, 15625, 1000);
    const double c = tone_amp(y + 15625, 15625, 15625, 67);
    const double other = tone_amp(y + 15625, 15625, 15625, 88);
    printf("sx1262 rx: tuned %+d Hz, 1 kHz %.0f Hz, 67 Hz %.0f Hz, 88 Hz %.1f Hz\n", tuned, v, c, other);
    CHECK(v > 750 && v < 2250, "voice deviation %.0f", v);
    CHECK(c > 150 && c < 450, "tone deviation %.0f", c);
    CHECK(other < 0.1 * c, "stray tone %.1f", other);
    free(y);

    CHECK(fabs(10 * log10(sx_fm_power(-60) / 32768 / 32768) + 20) < 0.01, "power");
}

static void test_tx(void)
{
    static sx_fm_tx_t tx;
    sx_fm_tx_init(&tx);
    enum { BYTES = 25000 };                                     /* 2 s */
    static double y[BYTES * 2];
    size_t n = 0;
    double s1 = 0;
    double s2 = 0;
    double q = 1;
    for (int b = 0; b < BYTES; b++) {
        uint8_t byte = 0;
        for (int i = 0; i < 8; i++) {
            const double t = (8.0 * b + i) / 100000;
            const double x = 0.6 * sin(2 * M_PI * 1000 * t) + 0.12 * sin(2 * M_PI * 67 * t);
            s1 += x - q;
            s2 += s1 - q;
            q = s2 >= 0 ? 1 : -1;
            byte = (uint8_t)(byte << 1 | (q > 0));
        }
        int16_t out[2];
        const size_t k = sx_fm_tx(&tx, byte, out);
        for (size_t j = 0; j < k; j++) {
            y[n++] = out[j] * 32e6 / 33554432.0;                /* the synthesizer's step */
        }
    }
    CHECK(n == 200000u / SX_FM_TX_BITS, "rate: %zu", n);
    const double *s = y + SX_FM_TX_RATE / 2;
    const size_t m = SX_FM_TX_RATE;
    const double v = tone_amp(s, m, 1e5 / SX_FM_TX_BITS, 1000);
    const double c = tone_amp(s, m, 1e5 / SX_FM_TX_BITS, 67);
    double all = 0;
    double peak = 0;
    for (size_t i = 0; i < m; i++) {
        all += s[i] * s[i] / (double)m;
        peak = fmax(peak, fabs(s[i]));
    }
    const double noise = all - (v * v + c * c) / 2;
    const double snr = 10 * log10(v * v / 2 / noise);
    printf("sx1262 tx: 1 kHz %.0f Hz, 67 Hz %.0f Hz, SNR %.1f dB, peak %.0f Hz\n", v, c, snr, peak);
    CHECK(fabs(v - 1500) < 45, "voice deviation %.0f", v);
    CHECK(fabs(c - 300) < 9, "tone deviation %.0f", c);
    CHECK(snr > 30, "sigma-delta noise left: %.1f dB", snr);
    CHECK(peak < 2500, "peak deviation %.0f", peak);
}

int main(void)
{
    test_pick();
    test_floor();
    test_rx();
    test_tx();
    if (fails) {
        printf("%d failures\n", fails);
        return 1;
    }
    printf("sx1262_fm: OK\n");
    return 0;
}
