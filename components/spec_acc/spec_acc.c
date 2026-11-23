#include "spec_acc.h"

#include <string.h>

/* How the floor follows a step -- the analyser's constants, so both screens
 * call the same reading a signal. */
#define FLOOR_FALL   0.5f
#define FLOOR_RISE   (1.0f / 64.0f)
#define WOBBLE_ALPHA (1.0f / 16.0f)

void spec_acc_init(spec_acc_t *a, uint16_t n, uint8_t row_sweeps, int8_t *rows)
{
    memset(a, 0, sizeof *a);
    a->n = n > SPEC_STEPS_MAX ? SPEC_STEPS_MAX : n;
    a->row_sweeps = row_sweeps ? row_sweeps : 1;
    a->rows = rows;
    for (uint16_t i = 0; i < SPEC_STEPS_MAX; i++) {
        a->cur[i] = SPEC_NONE;
        a->last[i] = SPEC_NONE;
        a->floor_[i] = SPEC_NONE;
    }
    if (rows) {
        memset(rows, SPEC_NONE, (size_t)SPEC_ROWS * a->n);
    }
}

static int8_t to_i8(float dbm)
{
    if (dbm <= SPEC_NONE) {
        return SPEC_NONE;
    }
    if (dbm >= 0.0f) {
        return 0;
    }
    /* Round to the nearest dB, half away from zero: -60.5 is -61. */
    const int v = (int)(dbm - 0.5f);
    return (int8_t)(v <= SPEC_NONE ? SPEC_NONE + 1 : v);
}

static float margin(const spec_acc_t *a, uint16_t i)
{
    const float w = 3.0f * a->wobble[i];
    return w > SPEC_MARGIN_DB ? w : SPEC_MARGIN_DB;
}

bool spec_acc_is_hit(const spec_acc_t *a, uint16_t i, float dbm)
{
    if (i >= a->n || dbm <= SPEC_NONE || a->floor_[i] <= SPEC_NONE) {
        return false;
    }
    return dbm - a->floor_[i] > margin(a, i);
}

void spec_acc_push(spec_acc_t *a, const float *dbm)
{
    for (uint16_t i = 0; i < a->n; i++) {
        const float r = dbm[i];
        const int8_t v = to_i8(r);
        a->last[i] = v;
        if (v > a->cur[i]) {
            a->cur[i] = v;
        }
        if (v == SPEC_NONE) {
            continue;
        }

        /* The first reading is the floor: a step busy from the start is busy,
         * not found. */
        if (a->floor_[i] <= SPEC_NONE) {
            a->floor_[i] = r;
            continue;
        }
        const float above = r - a->floor_[i];
        if (above <= margin(a, i)) {
            a->floor_[i] += above * (above < 0.0f ? FLOOR_FALL : FLOOR_RISE);
            a->wobble[i] += ((above < 0.0f ? -above : above) - a->wobble[i]) * WOBBLE_ALPHA;
        } else {
            /* A carrier that stays settles into the floor, eight times slower
             * than a quiet step drifts. */
            a->floor_[i] += above * FLOOR_RISE / 8.0f;
        }
    }

    a->sweeps++;
    if (++a->in_row < a->row_sweeps) {
        return;
    }

    if (a->rows) {
        memcpy(&a->rows[(size_t)a->head * a->n], a->cur, a->n);
    }
    a->head = (uint16_t)((a->head + 1) % SPEC_ROWS);
    if (a->rows_done < SPEC_ROWS) {
        a->rows_done++;
    }
    a->in_row = 0;
    for (uint16_t i = 0; i < a->n; i++) {
        a->cur[i] = SPEC_NONE;
    }
}

int8_t spec_acc_max(const spec_acc_t *a, uint16_t i, uint16_t win_rows)
{
    if (i >= a->n) {
        return SPEC_NONE;
    }
    int8_t m = a->cur[i];
    if (!a->rows) {
        return m;
    }
    const uint16_t k = win_rows < a->rows_done ? win_rows : a->rows_done;
    for (uint16_t r = 0; r < k; r++) {
        const uint16_t slot = (uint16_t)((a->head + SPEC_ROWS - 1 - r) % SPEC_ROWS);
        const int8_t v = a->rows[(size_t)slot * a->n + i];
        if (v > m) {
            m = v;
        }
    }
    return m;
}

uint16_t spec_acc_peak(const spec_acc_t *a, uint16_t win_rows)
{
    uint16_t best = 0;
    int8_t bv = SPEC_NONE;
    for (uint16_t i = 0; i < a->n; i++) {
        const int8_t v = spec_acc_max(a, i, win_rows);
        if (v > bv) {
            bv = v;
            best = i;
        }
    }
    return best;
}

size_t spec_acc_rows(const spec_acc_t *a, int8_t *dst, size_t max)
{
    if (!a->rows || !dst) {
        return 0;
    }
    const size_t k = max < a->rows_done ? max : a->rows_done;
    for (size_t r = 0; r < k; r++) {
        const uint16_t slot = (uint16_t)((a->head + SPEC_ROWS - 1 - r) % SPEC_ROWS);
        memcpy(&dst[r * a->n], &a->rows[(size_t)slot * a->n], a->n);
    }
    return k;
}
