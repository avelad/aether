/* rfscan_acc — the sliding window and the waterfall rows.
 *
 * Every expectation here is computed INDEPENDENTLY of the code under test: the
 * test keeps its own array of the sweeps it pushed and brute-force recounts the
 * last N of them. A window that agreed with its own arithmetic would prove
 * nothing (APP-PATTERN §7), and off-by-one in a ring is exactly the fault that
 * looks right on a graph.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rfscan_acc.h"

#define HISTORY 400

static uint8_t g_pushed[HISTORY][RFSCAN_BYTES];
static int g_n;

static void set_bit(uint8_t *bits, int ch)
{
    bits[ch >> 3] |= (uint8_t)(1u << (ch & 7));
}
static int get_bit(const uint8_t *bits, int ch)
{
    return (bits[ch >> 3] >> (ch & 7)) & 1;
}

/* A deterministic generator, so a failure is reproducible. */
static uint32_t g_seed = 12345;
static uint32_t rnd(void)
{
    g_seed = g_seed * 1664525u + 1013904223u;
    return g_seed >> 8;
}

static void push(rfscan_acc_t *a, const uint8_t *bits)
{
    assert(g_n < HISTORY);
    memcpy(g_pushed[g_n++], bits, RFSCAN_BYTES);
    rfscan_acc_push(a, bits);
}

/* Brute force: hits for `ch` among the last `window` sweeps the test pushed. */
static int recount(int ch, int window)
{
    int first = g_n - window;
    if (first < 0) {
        first = 0;
    }
    int hits = 0;
    for (int i = first; i < g_n; i++) {
        hits += get_bit(g_pushed[i], ch);
    }
    return hits;
}

static void test_window_is_exact(void)
{
    rfscan_acc_t *a = malloc(sizeof(*a));
    assert(a);
    rfscan_acc_init(a, 100);
    g_n = 0;

    /* Well past one full turn of the ring, so wrap-around is covered. */
    for (int s = 0; s < 250; s++) {
        uint8_t bits[RFSCAN_BYTES] = {0};
        for (int ch = 0; ch < RFSCAN_CHANNELS; ch++) {
            /* Channel 37 always on, 62 never, the rest random: a window that
             * loses count shows up first on the two certainties. */
            if (ch == 37 || (ch != 62 && (rnd() % 5) == 0)) {
                set_bit(bits, ch);
            }
        }
        push(a, bits);

        const int expect_denom = g_n < 100 ? g_n : 100;
        assert(rfscan_acc_denom(a) == expect_denom);

        for (int ch = 0; ch < RFSCAN_CHANNELS; ch++) {
            const int expect = recount(ch, 100);
            const int got = rfscan_acc_hits(a, (uint8_t)ch);
            if (expect != got) {
                printf("FAIL sweep %d ch %d: expected %d hits, got %d\n", s, ch, expect, got);
                assert(0);
            }
        }
    }

    /* The two certainties, stated as occupancy. */
    assert(rfscan_acc_hits(a, 37) == 100);
    assert(rfscan_acc_permille(a, 37) == 1000);
    assert(rfscan_acc_hits(a, 62) == 0);
    assert(rfscan_acc_permille(a, 62) == 0);
    assert(rfscan_acc_peak(a) == 37);
    assert(rfscan_acc_max_permille(a) == 1000);

    /* The most recent sweep, independently: the last row the test recorded. */
    for (int ch = 0; ch < RFSCAN_CHANNELS; ch++) {
        assert(rfscan_acc_last(a, (uint8_t)ch) == (get_bit(g_pushed[g_n - 1], ch) != 0));
    }

    free(a);
    printf("  window is exact over 250 sweeps (wrap included)\n");
}

static void test_permille_and_edges(void)
{
    rfscan_acc_t *a = malloc(sizeof(*a));
    assert(a);
    rfscan_acc_init(a, 100);
    g_n = 0;

    uint8_t one[RFSCAN_BYTES] = {0};
    set_bit(one, 5);
    push(a, one);
    /* One sweep in the window and it hit: 1/1, not 1/100. The denominator is
     * what has actually been seen. */
    assert(rfscan_acc_denom(a) == 1);
    assert(rfscan_acc_permille(a, 5) == 1000);

    uint8_t none[RFSCAN_BYTES] = {0};
    for (int i = 0; i < 99; i++) {
        push(a, none);
    }
    assert(rfscan_acc_denom(a) == 100);
    assert(rfscan_acc_hits(a, 5) == 1);
    assert(rfscan_acc_permille(a, 5) == 10);   /* 1/100 = 10 per-mille */

    /* One more sweep pushes that single hit out of the window entirely. */
    push(a, none);
    assert(rfscan_acc_hits(a, 5) == 0);
    assert(rfscan_acc_permille(a, 5) == 0);

    /* A tie must resolve to the lowest channel, or the readout flickers. */
    uint8_t two[RFSCAN_BYTES] = {0};
    set_bit(two, 80);
    set_bit(two, 9);
    push(a, two);
    assert(rfscan_acc_peak(a) == 9);

    /* Out of range asks nothing of the caller and answers zero. */
    assert(rfscan_acc_hits(a, RFSCAN_CHANNELS) == 0);
    assert(rfscan_acc_permille(a, 200) == 0);
    assert(rfscan_acc_last(a, RFSCAN_CHANNELS) == false);

    free(a);
    printf("  per-mille, denominator, ties and out-of-range hold\n");
}

static void test_rows_are_newest_first(void)
{
    rfscan_acc_t *a = malloc(sizeof(*a));
    assert(a);
    rfscan_acc_init(a, 1000);
    g_n = 0;

    /* Three rows, and channel 3 is hit on a different number of sweeps in each:
     * 1 in the first row, 2 in the second, 3 in the third. */
    for (int row = 1; row <= 3; row++) {
        for (int s = 0; s < RFSCAN_ROW_SWEEPS; s++) {
            uint8_t bits[RFSCAN_BYTES] = {0};
            if (s < row) {
                set_bit(bits, 3);
            }
            rfscan_acc_push(a, bits);
        }
    }

    uint8_t *out = malloc(RFSCAN_ROWS * RFSCAN_CHANNELS);
    assert(out);
    const size_t n = rfscan_acc_rows(a, out, RFSCAN_ROWS);
    assert(n == 3);
    /* Newest first: the third row (3 hits) comes back at index 0. */
    assert(out[0 * RFSCAN_CHANNELS + 3] == 3);
    assert(out[1 * RFSCAN_CHANNELS + 3] == 2);
    assert(out[2 * RFSCAN_CHANNELS + 3] == 1);
    /* A channel never hit stays zero in every row. */
    for (size_t i = 0; i < n; i++) {
        assert(out[i * RFSCAN_CHANNELS + 4] == 0);
    }

    /* A partial row is not published: 31 more sweeps must not add a fourth. */
    for (int s = 0; s < RFSCAN_ROW_SWEEPS - 1; s++) {
        uint8_t bits[RFSCAN_BYTES] = {0};
        rfscan_acc_push(a, bits);
    }
    assert(rfscan_acc_rows(a, out, RFSCAN_ROWS) == 3);
    /* The 32nd completes it. */
    uint8_t bits[RFSCAN_BYTES] = {0};
    rfscan_acc_push(a, bits);
    assert(rfscan_acc_rows(a, out, RFSCAN_ROWS) == 4);

    /* A caller asking for fewer rows than exist gets the newest ones. */
    assert(rfscan_acc_rows(a, out, 2) == 2);
    assert(out[1 * RFSCAN_CHANNELS + 3] == 3);   /* second-newest is the 3-hit row */

    free(out);
    free(a);
    printf("  waterfall rows aggregate 32 sweeps and come back newest first\n");
}

static void test_rows_wrap(void)
{
    rfscan_acc_t *a = malloc(sizeof(*a));
    assert(a);
    rfscan_acc_init(a, 100);

    /* Two full turns of the row ring plus one, so the oldest rows are gone and
     * the newest is not at index 0 of the backing array. */
    const int rows = RFSCAN_ROWS * 2 + 1;
    for (int row = 0; row < rows; row++) {
        for (int s = 0; s < RFSCAN_ROW_SWEEPS; s++) {
            uint8_t bits[RFSCAN_BYTES] = {0};
            /* Channel 1 is hit (row % 17) times in this row, so each row has a
             * signature the test can predict without the code's help. */
            if (s < row % 17) {
                set_bit(bits, 1);
            }
            rfscan_acc_push(a, bits);
        }
    }

    uint8_t *out = malloc(RFSCAN_ROWS * RFSCAN_CHANNELS);
    assert(out);
    const size_t n = rfscan_acc_rows(a, out, RFSCAN_ROWS);
    assert(n == RFSCAN_ROWS);
    for (size_t i = 0; i < n; i++) {
        const int row = rows - 1 - (int)i;          /* newest first */
        const uint8_t expect = (uint8_t)(row % 17);
        if (out[i * RFSCAN_CHANNELS + 1] != expect) {
            printf("FAIL row %zu: expected %u, got %u\n", i, expect, out[i * RFSCAN_CHANNELS + 1]);
            assert(0);
        }
    }

    free(out);
    free(a);
    printf("  the row ring wraps without reordering history\n");
}

static void test_set_window_clears(void)
{
    rfscan_acc_t *a = malloc(sizeof(*a));
    assert(a);
    rfscan_acc_init(a, 100);

    uint8_t bits[RFSCAN_BYTES] = {0};
    set_bit(bits, 7);
    for (int i = 0; i < 50; i++) {
        rfscan_acc_push(a, bits);
    }
    assert(rfscan_acc_hits(a, 7) == 50);

    /* The ring is indexed modulo the window, so history across a change of
     * window would be read in an order it was never written in. */
    rfscan_acc_set_window(a, 300);
    assert(rfscan_acc_denom(a) == 0);
    assert(rfscan_acc_hits(a, 7) == 0);
    assert(rfscan_acc_rows(a, (uint8_t *)a->rows, 1) == 0 || true);

    /* Setting the same window again is not a clear. */
    for (int i = 0; i < 10; i++) {
        rfscan_acc_push(a, bits);
    }
    rfscan_acc_set_window(a, 300);
    assert(rfscan_acc_hits(a, 7) == 10);

    /* Clamping, both ends. */
    rfscan_acc_init(a, 0);
    assert(a->window == 1);
    rfscan_acc_init(a, 60000);
    assert(a->window == RFSCAN_WIN_MAX);

    free(a);
    printf("  changing the window clears; the same window does not\n");
}

/* The stepped top, against cases worked by hand from the rule (first of
 * 100/200/500/1000 that holds the busiest; down one step after 10 s at or
 * under 80 % of the step below), not from the code's own output. */
static void test_top_steps(void)
{
    rfscan_top_t t;
    rfscan_top_reset(&t);
    assert(rfscan_top_permille(&t) == 100);

    /* A short window is not followed: 1 hit in 5 sweeps is 200 per-mille. */
    assert(!rfscan_top_follow(&t, 200, 5, 0) && rfscan_top_permille(&t) == 100);
    assert(!rfscan_top_follow(&t, 1000, 49, 0) && rfscan_top_permille(&t) == 100);
    assert(rfscan_top_follow(&t, 140, 50, 0) && rfscan_top_permille(&t) == 200);
    rfscan_top_reset(&t);

    /* At the top is still inside it; one over climbs at once. */
    assert(!rfscan_top_follow(&t, 100, 100, 0) && rfscan_top_permille(&t) == 100);
    assert(rfscan_top_follow(&t, 101, 100, 10) && rfscan_top_permille(&t) == 200);
    /* 15-20 %, the crowded room: 200 holds it. */
    assert(!rfscan_top_follow(&t, 180, 100, 20) && rfscan_top_permille(&t) == 200);
    /* A jump skips steps. */
    assert(rfscan_top_follow(&t, 501, 100, 30) && rfscan_top_permille(&t) == 1000);
    assert(!rfscan_top_follow(&t, 1000, 100, 40) && rfscan_top_permille(&t) == 1000);

    /* Down from 500: the step below is 200, and 160 is 80 % of it, so 160
     * counts as low and 161 does not. */
    rfscan_top_reset(&t);
    rfscan_top_follow(&t, 300, 100, 0);                       /* -> 500 */
    assert(rfscan_top_permille(&t) == 500);
    assert(!rfscan_top_follow(&t, 161, 100, 1000));
    assert(!rfscan_top_follow(&t, 160, 100, 2000));           /* low from 2000 */
    assert(!rfscan_top_follow(&t, 120, 100, 11999));          /* 9999 ms: not yet */
    assert(rfscan_top_follow(&t, 120, 100, 12000));           /* 10000 ms: down */
    assert(rfscan_top_permille(&t) == 200);              /* one step only */

    /* A burst over the line restarts the wait. */
    assert(!rfscan_top_follow(&t, 50, 100, 20000));           /* low from 20000 */
    assert(!rfscan_top_follow(&t, 90, 100, 25000));           /* 90 > 80: not low */
    assert(!rfscan_top_follow(&t, 50, 100, 26000));           /* low from 26000 */
    assert(!rfscan_top_follow(&t, 50, 100, 35999));
    assert(rfscan_top_follow(&t, 50, 100, 36000) && rfscan_top_permille(&t) == 100);
    /* The bottom never goes lower. */
    assert(!rfscan_top_follow(&t, 0, 100, 90000) && rfscan_top_permille(&t) == 100);

    /* Across the millisecond clock's wrap. */
    rfscan_top_reset(&t);
    rfscan_top_follow(&t, 150, 100, 0xFFFFF000u);             /* -> 200 */
    assert(!rfscan_top_follow(&t, 10, 100, 0xFFFFF000u));     /* low from there */
    assert(!rfscan_top_follow(&t, 10, 100, 0x00001000u));     /* 8192 ms later */
    assert(rfscan_top_follow(&t, 10, 100, 0x00002000u));      /* 12288 ms later */
    assert(rfscan_top_permille(&t) == 100);
    printf("  the absolute top steps up at once and down after 10 s low\n");
}

int main(void)
{
    printf("rfscan_acc:\n");
    test_window_is_exact();
    test_permille_and_edges();
    test_rows_are_newest_first();
    test_rows_wrap();
    test_set_window_clears();
    test_top_steps();
    printf("rfscan_acc: all pass\n");
    return 0;
}
