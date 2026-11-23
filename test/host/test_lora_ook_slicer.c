/* The LR2021's on-chip OOK slicer (components/board/pram/ook_slicer.h), on the
 * host: baseband built from a pulse list chosen here, with noise, must come
 * back as that list. The expectation is the list the signal was made from,
 * not anything the slicer produced. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ook_slicer.h"

#define RATE      125000.0
#define SAMPLE_US 8
#define BUF_PAIRS 120                   /* the chip's 480-byte FIFO buffer */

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
    return ((rng >> 11) + 0.5) / 9007199254740992.0;
}
static double gauss(void)
{
    return sqrt(-2.0 * log(uniform())) * cos(6.283185307179586 * uniform());
}

static int16_t *iq;
static size_t iq_pairs, iq_cap;

static void put_pair(double i, double q)
{
    if (iq_pairs == iq_cap) {
        iq_cap = iq_cap ? 2 * iq_cap : 1 << 16;
        iq = realloc(iq, iq_cap * 4);
    }
    if (i > 32767) {
        i = 32767;
    }
    if (i < -32768) {
        i = -32768;
    }
    if (q > 32767) {
        q = 32767;
    }
    if (q < -32768) {
        q = -32768;
    }
    iq[2 * iq_pairs] = (int16_t)lrint(i);
    iq[2 * iq_pairs + 1] = (int16_t)lrint(q);
    iq_pairs++;
}

/* `us` microseconds of carrier (amplitude `amp`, offset 7 kHz) or none, over
 * noise of `sigma` per component. The time base is continuous across calls. */
static double t_us, phase;
static void segment(double us, double amp, double sigma)
{
    const double end = t_us + us;
    while ((double)iq_pairs * SAMPLE_US < end) {
        phase += 6.283185307179586 * 7000.0 / RATE;
        put_pair(amp * cos(phase) + sigma * gauss(), amp * sin(phase) + sigma * gauss());
    }
    t_us = end;
}

static uint16_t ring_buf[OOK_RING_N];
static int32_t got[20000];
static size_t ngot;

/* Feed the buffer in the chip's block size, draining the ring as the host does. */
static void run_slicer(uint32_t sh, uint32_t *drops)
{
    struct ook_slicer s;
    struct ook_ring r;
    memset(&s, 0, sizeof s);
    memset(&r, 0, sizeof r);
    s.sh = sh;
    r.buf = ring_buf;
    ngot = 0;
    uint32_t carry = 0;
    for (size_t at = 0; at < iq_pairs; at += BUF_PAIRS) {
        size_t n = iq_pairs - at < BUF_PAIRS ? iq_pairs - at : BUF_PAIRS;
        ook_slice(&s, &r, iq + 2 * at, (uint32_t)n);
        while (r.tail != r.head) {
            uint16_t v = ring_buf[r.tail & (OOK_RING_N - 1)];
            r.tail++;
            int high = v & 0x8000;
            uint32_t len = v & 0x7FFF;
            if (high && len == 0x7FFF) {
                carry += len;
                continue;
            }
            uint32_t us = ((high ? carry : 0) + len) * SAMPLE_US;
            if (high) {
                carry = 0;
            }
            if (ngot < sizeof got / sizeof got[0]) {
                got[ngot++] = high ? (int32_t)us : -(int32_t)us;
            }
        }
    }
    if (drops) {
        *drops = r.drops;
    }
}

static void reset_signal(void)
{
    iq_pairs = 0;
    t_us = 0;
    phase = 0;
}

/* A PT2262-style remote: 12 tri-state bits, 350/1050 us, a sync gap of 31
 * units, four frames. Highs and gaps both checked against what was sent. */
static void test_remote(double snr_db, uint32_t sh)
{
    static const double unit = 350.0;
    const char *code = "0F1F00110F01";
    double sigma = 30.0, amp = sigma * sqrt(2.0) * pow(10.0, snr_db / 20.0);
    reset_signal();
    segment(60000, 0, sigma);                            /* learn the floor */
    double sent[256];
    int nsent = 0;
    for (int f = 0; f < 4; f++) {
        for (const char *c = code; *c; c++) {
            /* tri-state bit = two pulses: 0 = short-long short-long, 1 = long-short long-short,
             * F = short-long long-short */
            int a = *c == '1', b = *c == '1' || *c == 'F';
            for (int k = 0; k < 2; k++) {
                int longhigh = k ? b : a;
                double hi = longhigh ? 3 * unit : unit, lo = longhigh ? unit : 3 * unit;
                segment(hi, amp, sigma);
                sent[nsent++] = hi;
                segment(lo, 0, sigma);
                sent[nsent++] = -lo;
            }
        }
        segment(unit, amp, sigma);
        sent[nsent++] = unit;  /* sync */
        segment(31 * unit, 0, sigma);
        sent[nsent++] = -31 * unit;
    }
    segment(30000, 0, sigma);
    uint32_t drops = 0;
    run_slicer(sh, &drops);
    CHECK(drops == 0, "remote %.0f dB: %u runs dropped", snr_db, drops);

    /* The first high is the first sent pulse; every pulse and gap after it
     * must match to two samples (16 us), the slicer's edge uncertainty. */
    size_t i = 0;
    while (i < ngot && got[i] < 0) {
        i++;
    }
    int matched = 0;
    for (int k = 0; k < nsent - 1 && i < ngot; k++, i++) {
        double want = sent[k];
        double err = fabs(fabs((double)got[i]) - fabs(want));
        if ((got[i] > 0) != (want > 0) || err > 24.0) {
            CHECK(0, "remote %.0f dB: run %d is %d us, sent %.0f", snr_db, k, got[i], want);
            break;
        }
        matched++;
    }
    CHECK(matched == nsent - 1, "remote %.0f dB: %d of %d runs matched", snr_db, matched, nsent - 1);
}

/* Silence ends the frame: a 20 ms low run, again and again, never longer. */
static void test_frame_end(void)
{
    reset_signal();
    segment(60000, 0, 30.0);
    segment(2000, 3000, 30.0);
    segment(100000, 0, 30.0);
    run_slicer(0, NULL);
    int highs = 0, lows20 = 0, longer = 0;
    for (size_t i = 0; i < ngot; i++) {
        if (got[i] > 0) {
            highs++;
        } else if (-got[i] == OOK_FRAME_END * SAMPLE_US) {
            lows20++;
        } else if (-got[i] > (int32_t)(OOK_FRAME_END * SAMPLE_US)) {
            longer++;
        }
    }
    CHECK(highs == 1, "frame end: %d highs, want 1", highs);
    CHECK(lows20 >= 4, "frame end: %d 20 ms lows after a 100 ms silence", lows20);
    CHECK(longer == 0, "frame end: %d lows past 20 ms", longer);
}

/* A carrier longer than 15 bits of samples (262 ms) comes back whole once the
 * reader joins the pieces. */
static void test_long_carrier(void)
{
    reset_signal();
    segment(60000, 0, 30.0);
    segment(600000, 3000, 30.0);
    segment(30000, 0, 30.0);
    run_slicer(0, NULL);
    int32_t hi = 0;
    int highs = 0;
    for (size_t i = 0; i < ngot; i++) {
        if (got[i] > 0) {
            hi = got[i];
            highs++;
        }
    }
    CHECK(highs == 1, "long carrier: %d highs, want 1", highs);
    CHECK(abs(hi - 600000) <= 24, "long carrier: %d us, sent 600000", hi);
}

/* Full-scale samples saturate the sum instead of wrapping into a "quiet" one. */
static void test_full_scale(void)
{
    reset_signal();
    segment(60000, 0, 30.0);
    segment(5000, 40000.0, 30.0);                        /* clipped */
    segment(30000, 0, 30.0);
    run_slicer(0, NULL);
    int highs = 0;
    int32_t hi = 0;
    for (size_t i = 0; i < ngot; i++) {
        if (got[i] > 0) {
            hi = got[i];
            highs++;
        }
    }
    CHECK(highs == 1 && abs(hi - 5000) <= 24, "full scale: %d highs, %d us", highs, hi);
}

/* A reader that stops reading: runs past the ring's size are counted, not
 * written over the unread ones. */
static void test_ring_full(void)
{
    struct ook_slicer s;
    struct ook_ring r;
    memset(&s, 0, sizeof s);
    memset(&r, 0, sizeof r);
    r.buf = ring_buf;
    for (uint32_t i = 0; i < OOK_RING_N + 10; i++) {
        ook_emit(&r, i & 1, 5);
    }
    CHECK(r.head == OOK_RING_N && r.drops == 10, "ring full: head %u drops %u", r.head, r.drops);
    CHECK(ring_buf[0] == 5 && ring_buf[1] == 0x8005, "ring full: first runs overwritten");
}

int main(void)
{
    test_remote(20.0, 0);
    test_remote(12.0, 0);
    test_remote(20.0, 4);
    test_frame_end();
    test_long_carrier();
    test_full_scale();
    test_ring_full();
    free(iq);
    if (failures) {
        printf("lora ook slicer: %d failures\n", failures);
        return 1;
    }
    printf("lora ook slicer: ok\n");
    return 0;
}
