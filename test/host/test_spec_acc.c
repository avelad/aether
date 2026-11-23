/* spec_acc against an independent recount: every sweep pushed is also kept
 * here raw, and the windowed maximum, the rows and the peak are recomputed
 * from that history by brute force -- never from the accumulator's own
 * state. The floor is checked against hand-worked sequences. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "spec_acc.h"

static int fails;
#define CHECK(c, msg)                    \
    do {                                 \
        if (!(c)) {                      \
            printf("  FAIL: %s\n", msg); \
            fails++;                     \
        }                                \
    } while (0)

#define N      40
#define RS     3
#define SWEEPS 700   /* > SPEC_ROWS * RS, so the ring wraps */

static int8_t s_rows[SPEC_ROWS * N];
static spec_acc_t s_acc;
static float hist[SWEEPS][N];

static int8_t round_db(float v)
{
    if (v <= SPEC_NONE) {
        return SPEC_NONE;
    }
    /* -60.5 -> -61, -60.4 -> -60: nearest, half away from zero. */
    int r = (int)(v < 0 ? v - 0.5f : v + 0.5f);
    return (int8_t)r;
}

/* The max at step i over the last `win` COMPLETED rows plus the partial one,
 * from the raw history alone. */
static int8_t brute_max(int done, int i, int win)
{
    const int full = done / RS;            /* completed rows */
    const int first_row = full - win < 0 ? 0 : full - win;
    int8_t m = SPEC_NONE;
    for (int s = first_row * RS; s < done; s++) {
        const int8_t v = round_db(hist[s][i]);
        if (v > m) {
            m = v;
        }
    }
    return m;
}

static void test_window(void)
{
    printf("Windowed maximum against a recount\n");
    srand(7);
    spec_acc_init(&s_acc, N, RS, s_rows);
    int bad = 0;
    for (int s = 0; s < SWEEPS; s++) {
        for (int i = 0; i < N; i++) {
            float v = -100.0f + (float)(rand() % 200) / 10.0f;   /* -100.0 .. -80.1 */
            if (rand() % 23 == 0) {
                v = -40.0f - (float)(rand() % 30);
            }
            if (i == 5 && s % 50 == 0) {
                v = SPEC_NONE;             /* a missed read */
            }
            hist[s][i] = v;
        }
        spec_acc_push(&s_acc, hist[s]);
        const int done = s + 1;
        static const int wins[] = {1, 4, 10, SPEC_ROWS};
        for (unsigned w = 0; w < sizeof wins / sizeof wins[0]; w++) {
            /* A window longer than the ring is the ring. */
            int win = wins[w];
            const int kept = done / RS < SPEC_ROWS ? done / RS : SPEC_ROWS;
            if (win > kept) {
                win = kept;
            }
            for (int i = 0; i < N; i++) {
                if (spec_acc_max(&s_acc, (uint16_t)i, (uint16_t)wins[w]) != brute_max(done, i, win)) {
                    bad++;
                }
            }
        }
    }
    CHECK(bad == 0, "every windowed maximum matches the recount, through the wrap");
    CHECK(s_acc.sweeps == SWEEPS, "every sweep counted");
    CHECK(s_acc.rows_done == SPEC_ROWS, "the ring is full after wrapping");
}

static void test_rows_newest_first(void)
{
    printf("Rows come back newest first\n");
    static int8_t out[SPEC_ROWS * N];
    const size_t k = spec_acc_rows(&s_acc, out, 5);
    CHECK(k == 5, "five rows asked, five given");
    const int full = SWEEPS / RS;
    int bad = 0;
    for (int r = 0; r < 5; r++) {
        const int row = full - 1 - r;
        for (int i = 0; i < N; i++) {
            int8_t m = SPEC_NONE;
            for (int s = row * RS; s < row * RS + RS; s++) {
                const int8_t v = round_db(hist[s][i]);
                if (v > m) {
                    m = v;
                }
            }
            if (out[r * N + i] != m) {
                bad++;
            }
        }
    }
    CHECK(bad == 0, "row r is the max over its own three sweeps, newest row first");
}

static void test_peak(void)
{
    printf("Peak\n");
    static int8_t rows[SPEC_ROWS * 8];
    spec_acc_t a;
    spec_acc_init(&a, 8, 1, rows);
    CHECK(spec_acc_peak(&a, 10) == 0, "nothing read: step 0");
    float sw[8];
    for (int i = 0; i < 8; i++) {
        sw[i] = -95.0f;
    }
    sw[6] = -50.0f;
    spec_acc_push(&a, sw);
    sw[6] = -95.0f;
    sw[2] = -60.0f;
    spec_acc_push(&a, sw);
    CHECK(spec_acc_peak(&a, 10) == 6, "the burst a sweep ago still wins inside the window");
    CHECK(spec_acc_peak(&a, 1) == 2, "outside it, the newer one does");
}

static void test_floor(void)
{
    printf("Floor\n");
    static int8_t rows[SPEC_ROWS * 1];
    spec_acc_t a;
    spec_acc_init(&a, 1, 1, rows);
    float v = -95.0f;
    spec_acc_push(&a, &v);
    CHECK(a.floor_[0] == -95.0f, "the first reading is the floor");

    v = -99.0f;
    spec_acc_push(&a, &v);
    CHECK(a.floor_[0] == -97.0f, "a quieter reading pulls it halfway down at once");

    /* A remote held for 20 sweeps, 40 dB up: a hit every time, and the floor
     * moves by 1/512 of the excess per sweep. */
    v = -57.0f;
    CHECK(spec_acc_is_hit(&a, 0, v), "40 dB over the floor is a hit");
    const float before = a.floor_[0];
    for (int k = 0; k < 20; k++) {
        spec_acc_push(&a, &v);
    }
    CHECK(a.floor_[0] - before < 2.0f, "twenty sweeps of a remote barely move the floor");
    CHECK(spec_acc_max(&a, 0, 5) == -57, "and the window holds it");

    /* Back to quiet: the hit stops counting once the window has passed. */
    v = -97.0f;
    for (int k = 0; k < 6; k++) {
        spec_acc_push(&a, &v);
    }
    CHECK(spec_acc_max(&a, 0, 5) == -97, "five rows later the burst is out of a five-row window");
    CHECK(!spec_acc_is_hit(&a, 0, -90.0f), "7 dB over the floor is not a hit");
    CHECK(!spec_acc_is_hit(&a, 0, SPEC_NONE), "no reading is never a hit");
}

static void test_rounding(void)
{
    printf("Rounding\n");
    static int8_t rows[SPEC_ROWS * 3];
    spec_acc_t a;
    spec_acc_init(&a, 3, 1, rows);
    float v[3] = {-60.5f, -60.4f, 3.0f};
    spec_acc_push(&a, v);
    CHECK(a.last[0] == -61, "-60.5 rounds away from zero");
    CHECK(a.last[1] == -60, "-60.4 rounds to -60");
    CHECK(a.last[2] == 0, "a positive reading is clamped to 0 dBm");
}

static void test_extended_capacity(void)
{
    /* Known answer beyond 512 steps: the last step alone
     * receives a carrier, and its amplitude must survive the row window. */
    enum {
        EXTENDED_STEPS = 532
    };
    static int8_t rows[SPEC_ROWS * EXTENDED_STEPS];
    static float values[EXTENDED_STEPS];
    static spec_acc_t acc;
    spec_acc_init(&acc, EXTENDED_STEPS, 1, rows);
    for (int i = 0; i < EXTENDED_STEPS; i++) {
        values[i] = -100.0f;
    }
    spec_acc_push(&acc, values);
    values[EXTENDED_STEPS - 1] = -40.0f;
    spec_acc_push(&acc, values);
    CHECK(acc.n == EXTENDED_STEPS, "all extended-band steps are retained");
    CHECK(spec_acc_peak(&acc, 2) == EXTENDED_STEPS - 1, "the final step can be the peak");
    CHECK(spec_acc_max(&acc, EXTENDED_STEPS - 1, 2) == -40, "final-step amplitude is exact");
}

int main(void)
{
    printf("spec_acc host tests\n");
    test_window();
    test_rows_newest_first();
    test_peak();
    test_floor();
    test_rounding();
    test_extended_capacity();
    if (fails) {
        printf("%d FAILED\n", fails);
        return 1;
    }
    printf("spec_acc: all pass\n");
    return 0;
}
