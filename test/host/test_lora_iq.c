/* The LR2021's I/Q paths on the host.
 *
 * - lora_fsk_iq.c, against arithmetic: how many pairs a list takes, where the
 *   bursts end, the tail each one ends with, and the frequency each run and
 *   tail turns at, measured from the pairs
 *   themselves (the phase between neighbours), not from the accumulator that
 *   wrote them.
 * - The numbers board_lora_iq.cpp hands lr2021-sdr's library
 *   (lora_iq_params.h), run through the library against its chip simulator
 *   (libraries/lr2021-iq/src/lr2021_sim.c): the receive configuration over
 *   100 MHz-2.74 GHz, a session that reads the simulator's counter pattern
 *   back without a gap, and an FSK burst the simulator consumes byte for byte.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lora_fsk_iq.h"
#include "lora_iq_params.h"
#include "lr2021_iq.h"
#include "lr2021_iq_dev.h"
#include "lr2021_iq_tx.h"
#include "lr2021_sim.h"

static int fails;
#define CHECK(c)                                                                  \
    do {                                                                          \
        if (!(c)) {                                                               \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); \
            fails++;                                                              \
        }                                                                         \
    } while (0)

static const double PI = 3.14159265358979323846;

/* Mean frequency over pairs (a, b], in Hz, from the angle between neighbours. */
static double mean_hz(const int8_t *iq, size_t a, size_t b, uint32_t rate)
{
    double sum = 0;
    for (size_t n = a + 1; n <= b; n++) {
        const double i0 = iq[2 * (n - 1)], q0 = iq[2 * (n - 1) + 1];
        const double i1 = iq[2 * n], q1 = iq[2 * n + 1];
        sum += atan2(q1 * i0 - i1 * q0, i1 * i0 + q1 * q0);
    }
    return sum / (double)(b - a) * rate / (2 * PI);
}

static void test_fsk_counts(void)
{
    /* 2512 us at 125,000 pairs a second: 314 pairs. */
    const int32_t a[] = {1000, -1000, 504, -8};
    CHECK(lora_fsk_iq_pairs(a, 4, 125000) == 314);

    /* 2000 runs of 3 us, each 0.375 of a pair: rounded per run they would
     * make 0 or 2000 pairs; on the absolute time they make 6000 us = 750. */
    static int32_t b[2000];
    for (int i = 0; i < 2000; i++) {
        b[i] = i & 1 ? -3 : 3;
    }
    CHECK(lora_fsk_iq_pairs(b, 2000, 125000) == 750);
    static int8_t out[2 * 1000];
    lora_fsk_iq_cursor cur = {0};
    CHECK(lora_fsk_iq_fill(b, 2000, 125000, 2380, 48, &cur, out, 1000) == 750 + 8);
    CHECK(lora_fsk_iq_fill(b, 2000, 125000, 2380, 48, &cur, out, 1000) == 0);

    /* Room for the tail and nothing else writes nothing. */
    memset(&cur, 0, sizeof cur);
    CHECK(lora_fsk_iq_fill(b, 2000, 125000, 2380, 48, &cur, out, 8) == 0 && cur.pulse == 0);

    /* Ends round to the nearest pair: 12 us is 1.5 pairs and ends on the
     * 2nd, 24 us is 3.0 and ends on the 3rd -- runs of 2 and 1, which a
     * truncating rounding would make 1 and 2. */
    const int32_t c[] = {12, -12};
    memset(&cur, 0, sizeof cur);
    CHECK(lora_fsk_iq_fill(c, 2, 125000, 2380, 48, &cur, out, 2 + 8) == 2 + 8 && cur.pulse == 1);
    CHECK(lora_fsk_iq_fill(c, 2, 125000, 2380, 48, &cur, out, 2 + 8) == 1 + 8 && cur.pulse == 2);
}

static void test_fsk_frequency(uint32_t dev, double tol)
{
    /* +800 us, -800 us, +400 us, -400 us: 100, 100, 50 and 50 pairs, then
     * the tail. */
    const int32_t runs[] = {800, -800, 400, -400};
    static int8_t iq[2 * 310];
    lora_fsk_iq_cursor cur = {0};
    CHECK(lora_fsk_iq_fill(runs, 4, LORA_FSK_RATE, dev, LORA_FSK_RADIUS, &cur, iq, 310) == 300 + 8);
    /* A positive run is the carrier plus the deviation, as the CC1101's '1'.
     * The first pair of a run turns from the last of the one before. */
    const double f1 = mean_hz(iq, 0, 99, LORA_FSK_RATE);
    const double f2 = mean_hz(iq, 100, 199, LORA_FSK_RATE);
    const double f3 = mean_hz(iq, 200, 249, LORA_FSK_RATE);
    const double f4 = mean_hz(iq, 250, 299, LORA_FSK_RATE);
    /* The tail holds the last run's tone, a negative one here: not the
     * positive a fixed tone would give. */
    const double tail = mean_hz(iq, 299, 307, LORA_FSK_RATE);
    CHECK(fabs(f1 - dev) < dev * tol);
    CHECK(fabs(f2 + dev) < dev * tol);
    CHECK(fabs(f3 - dev) < dev * tol);
    CHECK(fabs(f4 + dev) < dev * tol);
    CHECK(fabs(tail + dev) < dev * tol);
    for (int n = 0; n < 308; n++) {
        const double r = hypot(iq[2 * n], iq[2 * n + 1]);
        CHECK(r > LORA_FSK_RADIUS - 1.5 && r < LORA_FSK_RADIUS + 1.5);
        /* lr2021-sdr's tested contract keeps |IQ| at or under 56. */
        CHECK(iq[2 * n] * iq[2 * n] + iq[2 * n + 1] * iq[2 * n + 1] <= 56 * 56);
    }
}

static void test_fsk_bursts(void)
{
    /* Ten runs of 40 pairs into bursts of 100, 92 of them for the list: each
     * burst ends on a run boundary, 80 pairs and the tail, never splitting a
     * run that could go whole. */
    int32_t r[10];
    for (int i = 0; i < 10; i++) {
        r[i] = i & 1 ? -320 : 320;
    }
    static int8_t buf[2 * 100];
    lora_fsk_iq_cursor cur = {0};
    size_t sizes[8], k = 0, n;
    while ((n = lora_fsk_iq_fill(r, 10, 125000, 2380, 48, &cur, buf, 100)) && k < 8) {
        sizes[k++] = n;
    }
    CHECK(k == 5);
    for (size_t i = 0; i < k; i++) {
        CHECK(sizes[i] == 80 + 8);
    }

    /* One run of 250 pairs is split, 92 + 92 + 66, each with its tail, and
     * the phase runs on across the cut: the pairs either side are one step
     * apart. The last burst adds the 8 us run, one pair, and its tail is at
     * that run's tone. */
    const int32_t one[] = {2000, -8};
    static int8_t all[2 * 300]; /* 275 pairs, and room for a third call of 100 */
    memset(&cur, 0, sizeof cur);
    size_t at = 0;
    k = 0;
    while ((n = lora_fsk_iq_fill(one, 2, 125000, 2380, 48, &cur, all + 2 * at, 100)) && k < 8) {
        sizes[k++] = n;
        at += n;
    }
    CHECK(k == 3 && sizes[0] == 100 && sizes[1] == 100 && sizes[2] == 67 + 8);
    CHECK(at == 275);
    CHECK(fabs(mean_hz(all, 265, 274, 125000) + 2380) < 2380 * 0.25);
    CHECK(fabs(mean_hz(all, 95, 105, 125000) - 2380) < 2380 * 0.25);
    CHECK(fabs(mean_hz(all, 195, 205, 125000) - 2380) < 2380 * 0.25);
}

/* --- through the library, against the simulator ---------------------------- */

typedef struct {
    uint64_t pairs, blocks, gaps, stop_after;
    uint16_t last;
} counter;

/* The simulator's counter pattern: I is the chip's pair count, little-endian,
 * so every pair is the one before plus one. A block the sink refuses is not
 * counted, as the library does not count it. */
static bool count(void *c, const uint8_t *d, size_t n, uint64_t first)
{
    counter *k = c;
    if (first != k->pairs) {
        k->gaps++;
    }
    for (size_t i = 0; i + 4 <= n; i += 4) {
        const uint16_t v = (uint16_t)(d[i] | d[i + 1] << 8);
        if ((k->pairs || i) && v != (uint16_t)(k->last + 1)) {
            k->gaps++;
        }
        k->last = v;
    }
    k->blocks++;
    if (k->stop_after && k->blocks >= k->stop_after) {
        return false;
    }
    k->pairs += n / 4;
    return true;
}

/* board_lora_iq.cpp's configure(): the same receive configuration. */
static lr2021_iq_rx rx_for(uint32_t hz)
{
    lr2021_iq_rx rx = {0};
    rx.frequency_hz = hz;
    rx.bandwidth_hz = 31250;
    rx.gain_step = 10;
    rx.path = LR2021_IQ_PATH_AUTO;
    rx.route = LR2021_IQ_ROUTE_SOURCE2;
    return rx;
}

static void test_library(void)
{
    static lr2021_sim sim;
    static lr2021_iq_dev dev;
    lr2021_sim_init(&sim);
    const lr2021_iq_bus bus = lr2021_sim_bus(&sim);
    lr2021_iq_rx rx = rx_for(433920000u);
    CHECK(!lr2021_iq_dev_open(&dev, &bus, NULL, &rx));

    /* The range the screens offer: LF below 1.5 GHz, HF from there to
     * 2.74 GHz. */
    rx = rx_for(100000000u);
    CHECK(!lr2021_iq_dev_configure(&dev, &rx) && sim.path == 0 && !dev.errors && sim.freq == 100000000u);

    /* Below 100 MHz the ROM is left at 100 and the word moves the synthesizer
     * at receive. The word is MHz x 2^20 (lr2021-sdr, research/below-100mhz):
     * 85 x 1048576, and nothing from 100 MHz up. */
    CHECK(lr2021_iq_low_word(85000000u) == 89128960u && !lr2021_iq_low_word(100000000u));
    rx = rx_for(85000000u);
    CHECK(!lr2021_iq_dev_configure(&dev, &rx) && sim.path == 0 && !dev.errors && sim.rom_freq == 100000000u);
    CHECK(!dev.hal.receive(dev.hal.context) && sim.freq == 85000000u);
    CHECK(!dev.hal.standby(dev.hal.context));
    /* A synthesizer that does not follow is an error, not a receiver. */
    sim.no_low_lock = true;
    CHECK(!lr2021_iq_dev_configure(&dev, &rx) && dev.hal.receive(dev.hal.context) == LR2021_IQ_DATA);
    sim.no_low_lock = false;
    rx = rx_for(1499000000u);
    CHECK(!lr2021_iq_dev_configure(&dev, &rx) && sim.path == 0);
    rx = rx_for(1500000000u);
    CHECK(!lr2021_iq_dev_configure(&dev, &rx) && sim.path == 1 && !dev.errors);
    rx = rx_for(2740000000u);
    CHECK(!lr2021_iq_dev_configure(&dev, &rx) && sim.path == 1 && sim.step == 10);
    rx = rx_for(2741000000u);
    CHECK(lr2021_iq_dev_configure(&dev, &rx) == LR2021_IQ_ARGUMENT);

    /* The receive session as board_lora_iq.cpp runs it: open-ended, stopped
     * by the sink, every pair in order, and fewer level reads than passes. */
    rx = rx_for(433920000u);
    CHECK(!lr2021_iq_dev_configure(&dev, &rx));
    static uint8_t staging[LORA_IQ_CHECK_BYTES + LORA_IQ_FIFO_READ];
    lr2021_iq_session s = {0};
    s.fifo_capacity = 1024;
    s.max_read = LORA_IQ_FIFO_READ;
    s.check_bytes = LORA_IQ_CHECK_BYTES;
    s.buffer = staging;
    s.buffer_size = sizeof staging;
    s.level_every = LORA_IQ_LEVEL_EVERY;
    counter k = {0};
    k.stop_after = 200;
    lr2021_iq_result r;
    CHECK(!lr2021_iq_stream_session(&dev.hal, &s, count, &k, &r));
    CHECK(r.stopped_by_sink && !k.gaps && k.blocks == 200 && r.nominal_rate_hz == 125000);
    CHECK(k.pairs == r.validated_bytes / 4 && k.pairs >= 199u * LORA_IQ_CHECK_BYTES / 4);
    CHECK(!(r.fifo_flags & 0x30) && r.max_fifo_level < 1024);
    CHECK(dev.profile.configured);

    /* An FSK burst as board_lora_fsk_tx sends it: inside the tested contract
     * (LR2021_IQ_TX_CHECKED), and the simulator consumes exactly the pairs. */
    int32_t runs[50];
    for (int i = 0; i < 50; i++) {
        runs[i] = i & 1 ? -400 : 400;
    }
    static int8_t iq[2 * LR2021_IQ_TX_MAX_SAMPLES];
    lora_fsk_iq_cursor cur = {0};
    const size_t n =
        lora_fsk_iq_fill(runs, 50, LORA_FSK_RATE, 2380, LORA_FSK_RADIUS, &cur, iq, LR2021_IQ_TX_MAX_SAMPLES);
    CHECK(n == 2500 + 8);
    static uint8_t captured[2 * 2508 + 64];
    sim.tx_capture = captured;
    sim.tx_capacity = sizeof captured;
    sim.tx_captured = 0;
    lr2021_iq_tx t = {0};
    t.samples = iq;
    t.pairs = n;
    t.repeats = 1;
    t.rate_hz = LORA_FSK_RATE;
    t.frequency_hz = 433920000u;
    t.power_half_db = LR2021_IQ_TX_MAX_POWER;
    t.pa = LR2021_IQ_PA_LF;
    t.flags = LR2021_IQ_TX_CHECKED;
    lr2021_iq_tx_result tr;
    CHECK(!lr2021_iq_transmit(&dev.hal, NULL, &t, &tr));
    CHECK(sim.tx_captured == 2 * n && tr.queued_bytes == 2 * n && !(tr.tx_flags & 0x30));
    CHECK(!memcmp(captured, iq, 2 * n));

    /* The longest burst the transmit fills is still inside the contract. */
    t.pairs = LR2021_IQ_TX_MAX_SAMPLES;
    CHECK(!lr2021_iq_tx_check(&t) && !lr2021_iq_tx_untested(&t));
    /* Above +10 dBm it would not be: board_lora_fsk_tx caps the power. */
    t.power_half_db = LR2021_IQ_TX_MAX_POWER + 2;
    CHECK(lr2021_iq_tx_check(&t) == LR2021_IQ_ARGUMENT);
}

int main(void)
{
    test_fsk_counts();
    /* FM238 is sent; a 15 kHz tone (inside the measured flat range) checks
     * the arithmetic at a wider deviation. FM476 is refused (below). */
    test_fsk_frequency(15000, 0.01);
    test_fsk_frequency(2380, 0.03);
    CHECK(2380u <= LORA_FSK_MAX_DEV_HZ && 47607u > LORA_FSK_MAX_DEV_HZ);
    test_fsk_bursts();
    test_library();
    if (fails) {
        fprintf(stderr, "lora_iq: %d failed\n", fails);
        return 1;
    }
    puts("lora_iq: FSK pairs, the receive session and the I/Q burst on the simulator pass");
    return 0;
}
