/* Host test for the scan maths: no hardware, no ESP-IDF, no LVGL.
 *
 * Every expected number here is worked out by hand from the formula or the
 * channel plan, never read back from the implementation — a channel rater that
 * agrees with itself will happily recommend the busiest channel in the flat.
 *
 * Build+run with test/host/run.sh.
 */
#include <stdio.h>
#include <math.h>
#include <string.h>

#include "scan_metrics.h"

static int fails;

#define CHECK(c, m)                    \
    do {                               \
        if (!(c)) {                    \
            printf("  FAIL: %s\n", m); \
            fails++;                   \
        }                              \
    } while (0)

static void feq(float got, float want, float tol, const char *msg)
{
    if (!(fabsf(got - want) <= tol)) {
        printf("  FAIL: %s -> %.6f, want %.6f (tol %.6f)\n", msg, got, want, tol);
        fails++;
    }
}
static void ieq(int got, int want, const char *msg)
{
    if (got != want) {
        printf("  FAIL: %s -> %d, want %d\n", msg, got, want);
        fails++;
    }
}

/* ------------------------------------------------------------------- EMA */

static void test_ema(void)
{
    printf("EMA smoothing\n");

    /* The whole point: the first sample seeds. If this ever returns something
     * between 0 and the sample, every device on screen is born at the wrong
     * signal and crawls toward the right one. */
    scan_ema_t e = {0};
    feq(scan_ema_push(&e, -60.0f, 0.25f), -60.0f, 0.001f, "first sample seeds");

    /* -60 + 0.25 * (-40 - -60) = -60 + 5 = -55 */
    feq(scan_ema_push(&e, -40.0f, 0.25f), -55.0f, 0.001f, "second sample");
    /* -55 + 0.25 * (-40 - -55) = -55 + 3.75 = -51.25 */
    feq(scan_ema_push(&e, -40.0f, 0.25f), -51.25f, 0.001f, "third sample");

    /* alpha = 1 forgets everything but the newest reading. */
    scan_ema_t f = {0};
    scan_ema_push(&f, -90.0f, 1.0f);
    feq(scan_ema_push(&f, -30.0f, 1.0f), -30.0f, 0.001f, "alpha 1 tracks exactly");

    /* alpha = 0 freezes at the seed. */
    scan_ema_t g = {0};
    scan_ema_push(&g, -70.0f, 0.0f);
    feq(scan_ema_push(&g, -10.0f, 0.0f), -70.0f, 0.001f, "alpha 0 never moves");

    /* Out-of-range alpha is clamped, not honoured: alpha 5 would overshoot past
     * the sample and oscillate. */
    scan_ema_t h = {0};
    scan_ema_push(&h, -60.0f, 0.25f);
    feq(scan_ema_push(&h, -40.0f, 5.0f), -40.0f, 0.001f, "alpha > 1 clamps to 1");
    scan_ema_t i = {0};
    scan_ema_push(&i, -60.0f, 0.25f);
    feq(scan_ema_push(&i, -40.0f, -3.0f), -60.0f, 0.001f, "alpha < 0 clamps to 0");

    /* A reset must un-seed, or a device that vanishes and returns would keep
     * averaging against a stale value from minutes ago. */
    scan_ema_reset(&e);
    feq(scan_ema_push(&e, -80.0f, 0.25f), -80.0f, 0.001f, "reset re-seeds");

    CHECK(scan_ema_push(NULL, -50.0f, 0.25f) == -50.0f, "NULL filter passes through");
}

/* -------------------------------------------------------------- distance */

static void test_distance(void)
{
    printf("Log-distance model\n");

    /* At the reference power the answer is exactly one metre, whatever the
     * exponent — 10^0 = 1. */
    feq(scan_distance_m(-59, -59, SCAN_PLE_FREE_SPACE), 1.0f, 0.001f, "rssi == tx -> 1 m");
    feq(scan_distance_m(-59, -59, SCAN_PLE_CLUTTERED), 1.0f, 0.001f, "exponent cannot move 1 m");

    /* n = 2: every 20 dB of loss is a factor of ten in distance.
     * (-59 - -79) / (10*2) = 1.0 -> 10 m */
    feq(scan_distance_m(-79, -59, 2.0f), 10.0f, 0.01f, "20 dB down at n=2 -> 10 m");
    /* 10 dB -> 10^0.5 = 3.16228 */
    feq(scan_distance_m(-69, -59, 2.0f), 3.16228f, 0.001f, "10 dB down at n=2");
    /* Stronger than the reference is CLOSER than a metre, never negative. */
    feq(scan_distance_m(-49, -59, 2.0f), 0.31623f, 0.001f, "stronger than 1 m ref");

    /* Indoors the same loss means a shorter distance, because walls ate it.
     * (20)/(10*2.7) = 0.740741 -> 10^0.740741 = 5.50437 */
    feq(scan_distance_m(-79, -59, SCAN_PLE_INDOOR), 5.50437f, 0.001f, "n=2.7 shortens it");
    CHECK(scan_distance_m(-79, -59, SCAN_PLE_INDOOR) < scan_distance_m(-79, -59, 2.0f),
        "higher exponent always gives a shorter estimate");

    /* A beacon that advertises a different reference shifts everything. */
    feq(scan_distance_m(-79, -69, 2.0f), 3.16228f, 0.001f, "tx power is respected");

    /* Garbage exponent falls back rather than inverting the model. */
    feq(scan_distance_m(-79, -59, 0.0f), scan_distance_m(-79, -59, SCAN_PLE_INDOOR), 0.001f,
        "zero exponent falls back to indoor");
    feq(scan_distance_m(-79, -59, -2.0f), scan_distance_m(-79, -59, SCAN_PLE_INDOOR), 0.001f,
        "negative exponent falls back");
}

/* --------------------------------------------------------- channel plan */

static void test_centers(void)
{
    printf("Channel plan\n");

    ieq(scan_chan_center_mhz(1), 2412, "ch 1");
    ieq(scan_chan_center_mhz(6), 2437, "ch 6");
    ieq(scan_chan_center_mhz(11), 2462, "ch 11");
    ieq(scan_chan_center_mhz(13), 2472, "ch 13");

    /* 14 sits 12 MHz above 13, not 5. The formula would say 2477. */
    ieq(scan_chan_center_mhz(14), 2484, "ch 14 breaks the formula");
    CHECK(scan_chan_center_mhz(14) != 2407 + 5 * 14, "ch 14 is not 2477");

    ieq(scan_chan_center_mhz(0), 0, "ch 0 does not exist");
    ieq(scan_chan_center_mhz(15), 0, "ch 15 does not exist");
    ieq(scan_chan_center_mhz(-3), 0, "negative channel");
}

/* ---------------------------------------------------------- 20 MHz overlap */

static void test_overlap_20(void)
{
    printf("Overlap, 20 MHz\n");

    /* Channels are 5 MHz apart and 22 MHz wide, so each step sheds 5 of 22 and
     * the fifth step clears: (22 - 5d) / 22. */
    feq(scan_chan_overlap(6, SCAN_SEC_NONE, 6), 1.0000f, 0.001f, "same channel");
    feq(scan_chan_overlap(6, SCAN_SEC_NONE, 7), 0.7727f, 0.001f, "one apart  = 17/22");
    feq(scan_chan_overlap(6, SCAN_SEC_NONE, 8), 0.5455f, 0.001f, "two apart  = 12/22");
    feq(scan_chan_overlap(6, SCAN_SEC_NONE, 9), 0.3182f, 0.001f, "three apart = 7/22");
    feq(scan_chan_overlap(6, SCAN_SEC_NONE, 10), 0.0909f, 0.001f, "four apart  = 2/22");
    feq(scan_chan_overlap(6, SCAN_SEC_NONE, 11), 0.0000f, 0.001f, "five apart is clear");

    /* Symmetric at 20 MHz mode. */
    feq(scan_chan_overlap(6, SCAN_SEC_NONE, 4), 0.5455f, 0.001f, "two apart, below");
    feq(scan_chan_overlap(4, SCAN_SEC_NONE, 6), 0.5455f, 0.001f, "and the mirror");

    /* The fact the whole channel view exists to show: 1, 6 and 11 are the only
     * three channels in the band that do not overlap each other at all. */
    feq(scan_chan_overlap(1, SCAN_SEC_NONE, 6), 0.0f, 0.001f, "1 vs 6 clear");
    feq(scan_chan_overlap(6, SCAN_SEC_NONE, 11), 0.0f, 0.001f, "6 vs 11 clear");
    feq(scan_chan_overlap(1, SCAN_SEC_NONE, 11), 0.0f, 0.001f, "1 vs 11 clear");

    /* ...and the reason the width must be 22 and not 20: the popular
     * "1, 5, 9, 13" plan really does overlap, so the rater must never present
     * channel 5 as clear next to a loud AP on channel 1. At 20 MHz these would
     * abut exactly and score 0.0, which is bad advice dressed as arithmetic. */
    feq(scan_chan_overlap(1, SCAN_SEC_NONE, 5), 0.0909f, 0.001f, "1 vs 5 DO overlap");
    feq(scan_chan_overlap(5, SCAN_SEC_NONE, 9), 0.0909f, 0.001f, "5 vs 9 likewise");

    /* 14's odd spacing: 12 MHz from 13, so 10 of 22 MHz. */
    feq(scan_chan_overlap(14, SCAN_SEC_NONE, 13), 0.4545f, 0.001f, "14 vs 13");

    feq(scan_chan_overlap(0, SCAN_SEC_NONE, 6), 0.0f, 0.001f, "invalid emitter");
    feq(scan_chan_overlap(6, SCAN_SEC_NONE, 99), 0.0f, 0.001f, "invalid victim");
}

/* ---------------------------------------------------------- HT40 overlap */

static void test_overlap_40(void)
{
    printf("Overlap, HT40\n");

    /* HT40+ on channel 1: the block is centred at 2422 and spans 2402..2442.
     * Channel 6 spans 2426..2448, so 18 of its 22 MHz are covered. A 20 MHz AP
     * on channel 1 would not touch channel 6 at all — this is the entire reason
     * HT40 detection matters in a crowded band. */
    feq(scan_chan_overlap(1, SCAN_SEC_ABOVE, 6), 0.8182f, 0.001f, "HT40+ ch1 reaches ch6");
    CHECK(scan_chan_overlap(1, SCAN_SEC_NONE, 6) == 0.0f, "...where 20 MHz did not");

    /* It is asymmetric: widening downward moves it away from 6 entirely. */
    feq(scan_chan_overlap(1, SCAN_SEC_BELOW, 6), 0.0f, 0.001f, "HT40- ch1 misses ch6");

    /* A bonded block always covers its own primary completely. Getting this
     * wrong is how the first draft of this file ended up claiming an HT40 AP
     * interfered with its own channel LESS than a 20 MHz one — see the width
     * note in the header. */
    feq(scan_chan_overlap(1, SCAN_SEC_ABOVE, 1), 1.0f, 0.001f, "HT40+ covers its primary");
    feq(scan_chan_overlap(1, SCAN_SEC_BELOW, 1), 1.0f, 0.001f, "HT40- covers its primary");

    /* Channel 3 sits wholly inside the HT40+ block from channel 1. */
    feq(scan_chan_overlap(1, SCAN_SEC_ABOVE, 3), 1.0f, 0.001f, "HT40+ swallows ch3");

    /* The same reach, reproduced further up the band. */
    feq(scan_chan_overlap(6, SCAN_SEC_ABOVE, 11), 0.8182f, 0.001f, "HT40+ ch6 reaches ch11");

    /* An HT40 AP can never cover LESS than the same AP at 20 MHz. */
    for (int v = 1; v <= 13; v++) {
        float w20 = scan_chan_overlap(6, SCAN_SEC_NONE, v);
        float wa = scan_chan_overlap(6, SCAN_SEC_ABOVE, v);
        float wb = scan_chan_overlap(6, SCAN_SEC_BELOW, v);
        CHECK(wa >= w20 - 0.001f || wb >= w20 - 0.001f,
            "HT40 covers at least what 20 MHz did, on one side or the other");
    }
}

/* ------------------------------------------------------------ noise sums */

static void test_noise(void)
{
    printf("Channel noise\n");

    /* One AP squarely on the channel: the answer is simply its own power. */
    scan_ap_t one[] = {{6, -60, SCAN_SEC_NONE}};
    feq(scan_channel_noise_dbm(one, 1, 6), -60.0f, 0.01f, "single AP on channel");

    /* Two equal APs are 3 dB worse, not the same. This is the check that fails
     * loudly if anyone ever averages dBm instead of summing milliwatts. */
    scan_ap_t two[] = {{6, -60, SCAN_SEC_NONE}, {6, -60, SCAN_SEC_NONE}};
    feq(scan_channel_noise_dbm(two, 2, 6), -56.9897f, 0.01f, "two equal APs sum to +3 dB");
    CHECK(scan_channel_noise_dbm(two, 2, 6) > scan_channel_noise_dbm(one, 1, 6), "more APs is never quieter");

    /* Two channels away is 12/22 of the power: -60 + 10*log10(0.5455). */
    feq(scan_channel_noise_dbm(one, 1, 8), -62.6324f, 0.01f, "partial overlap costs 2.6 dB");

    /* Out of reach entirely. */
    feq(scan_channel_noise_dbm(one, 1, 11), SCAN_NOISE_FLOOR, 0.01f, "no overlap -> floor");
    feq(scan_channel_noise_dbm(NULL, 0, 6), SCAN_NOISE_FLOOR, 0.01f, "no APs -> floor");
    feq(scan_channel_noise_dbm(NULL, 5, 6), SCAN_NOISE_FLOOR, 0.01f, "NULL with count -> floor");
    feq(scan_channel_noise_dbm(one, 1, 42), SCAN_NOISE_FLOOR, 0.01f, "invalid victim -> floor");

    /* A strong distant-channel AP can still beat a weak one on-channel — which
     * is exactly the judgement a plain AP count cannot make. */
    scan_ap_t mix[] = {{6, -30, SCAN_SEC_NONE}};
    CHECK(scan_channel_noise_dbm(mix, 1, 8) > scan_channel_noise_dbm(one, 1, 6),
        "a loud neighbour beats a quiet squatter");
}

/* ------------------------------------------------------------- ranking */

static void test_rank(void)
{
    printf("Channel ranking\n");

    /* A typical flat: everyone on 1 and 6, nobody up top. */
    scan_ap_t aps[] = {
        {1, -45, SCAN_SEC_NONE},
        {1, -70, SCAN_SEC_NONE},
        {6, -50, SCAN_SEC_NONE},
        {6, -65, SCAN_SEC_NONE},
        {6, -80, SCAN_SEC_NONE},
    };
    int out[16];
    size_t n = scan_channel_rank(aps, 5, false, out, 16);

    ieq((int)n, 11, "without ch 13, eleven channels are ranked");

    /* Only 11 is five or more clear of both clusters, so it alone sits at the
     * floor. 10 is four from 6, which at 22 MHz is 2/22 of something, not
     * nothing — so the order is a clean walk away from the crowd. */
    ieq(out[0], 11, "quietest is 11");
    ieq(out[1], 10, "then 10");

    /* The judgement a plain AP count cannot make: the WORST channel to pick is
     * 1 and the second worst is 2 — which has no AP on it at all. It simply
     * catches nearly all of the loudest AP on 1 plus a share of the 6 cluster.
     * Anyone counting APs per channel would have offered 2 as a free lane. */
    ieq(out[10], 1, "busiest is 1");
    ieq(out[9], 2, "second busiest is 2, which hosts nothing");
    CHECK(scan_channel_noise_dbm(aps, 5, 2) > scan_channel_noise_dbm(aps, 5, 6),
        "an empty channel beside a loud one beats a busy channel");

    /* 14 must never be recommended, even though it is a real channel. */
    for (size_t i = 0; i < n; i++) {
        CHECK(out[i] != 14, "14 is never ranked");
    }
    /* Nor 12/13 unless asked for. */
    for (size_t i = 0; i < n; i++) {
        CHECK(out[i] <= 11, "12 and 13 withheld by default");
    }

    /* Europe: 12 and 13 join, and both are further from the crowd than 11, so
     * they tie with it at the floor and stable order puts the lowest first. */
    size_t m = scan_channel_rank(aps, 5, true, out, 16);
    ieq((int)m, 13, "with ch 13 allowed, thirteen are ranked");
    ieq(out[0], 11, "11, 12 and 13 all sit at the floor; 11 comes first");
    ieq(out[1], 12, "then 12, by stable order at equal score");
    ieq(out[2], 13, "then 13");

    /* A short buffer truncates rather than overflowing. */
    int small[3];
    memset(small, 0x5a, sizeof small);
    size_t k = scan_channel_rank(aps, 5, false, small, 3);
    ieq((int)k, 3, "truncates to the buffer");
    ieq(small[0], 11, "still quietest-first when truncated");

    CHECK(scan_channel_rank(aps, 5, false, NULL, 4) == 0, "NULL out is refused");
    CHECK(scan_channel_rank(aps, 5, false, out, 0) == 0, "zero-length out is refused");

    /* With nothing on the air every channel ties, so the order is just 1..11 —
     * a stable sort must not shuffle them. */
    size_t q = scan_channel_rank(NULL, 0, false, out, 16);
    ieq((int)q, 11, "empty air still ranks every channel");
    for (int i = 0; i < 11; i++) {
        ieq(out[i], i + 1, "empty air keeps natural order");
    }
}

int main(void)
{
    printf("scan_metrics host tests\n");
    test_ema();
    test_distance();
    test_centers();
    test_overlap_20();
    test_overlap_40();
    test_noise();
    test_rank();

    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("scan_metrics: all pass\n");
    return 0;
}
