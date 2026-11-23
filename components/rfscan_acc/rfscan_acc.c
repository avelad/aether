/* See include/rfscan_acc.h for why the window is exact and why a waterfall row
 * is 32 sweeps rather than one. */
#include "rfscan_acc.h"

#include <string.h>

static inline bool bit_at(const uint8_t *bits, uint8_t ch)
{
    return (bits[ch >> 3] >> (ch & 7)) & 1u;
}

static uint16_t clamp_window(uint16_t window)
{
    if (window == 0) {
        return 1;
    }
    if (window > RFSCAN_WIN_MAX) {
        return RFSCAN_WIN_MAX;
    }
    return window;
}

void rfscan_acc_clear(rfscan_acc_t *a)
{
    if (!a) {
        return;
    }
    const uint16_t keep = a->window;
    memset(a, 0, sizeof(*a));
    a->window = keep ? keep : RFSCAN_WIN_DEFAULT;
}

void rfscan_acc_init(rfscan_acc_t *a, uint16_t window)
{
    if (!a) {
        return;
    }
    memset(a, 0, sizeof(*a));
    a->window = clamp_window(window);
}

void rfscan_acc_set_window(rfscan_acc_t *a, uint16_t window)
{
    if (!a) {
        return;
    }
    const uint16_t w = clamp_window(window);
    if (w == a->window) {
        return;
    }
    a->window = w;
    rfscan_acc_clear(a);
}

void rfscan_acc_push(rfscan_acc_t *a, const uint8_t *bits)
{
    if (!a || !bits) {
        return;
    }

    uint8_t *slot = a->ring[a->head];

    /* The sweep falling out of the far end has to be subtracted before the new
     * one is written over it -- the ring slot is the same memory. */
    if (a->filled == a->window) {
        for (uint8_t ch = 0; ch < RFSCAN_CHANNELS; ch++) {
            if (bit_at(slot, ch) && a->counts[ch]) {
                a->counts[ch]--;
            }
        }
    } else {
        a->filled++;
    }

    memcpy(slot, bits, RFSCAN_BYTES);
    for (uint8_t ch = 0; ch < RFSCAN_CHANNELS; ch++) {
        if (bit_at(bits, ch)) {
            a->counts[ch]++;
        }
    }

    a->head = (uint16_t)((a->head + 1) % a->window);
    a->total++;
    memcpy(a->last, bits, RFSCAN_BYTES);

    for (uint8_t ch = 0; ch < RFSCAN_CHANNELS; ch++) {
        if (bit_at(bits, ch)) {
            a->row_acc[ch]++;
        }
    }
    if (++a->row_n >= RFSCAN_ROW_SWEEPS) {
        memcpy(a->rows[a->row_head], a->row_acc, RFSCAN_CHANNELS);
        a->row_head = (uint16_t)((a->row_head + 1) % RFSCAN_ROWS);
        if (a->row_filled < RFSCAN_ROWS) {
            a->row_filled++;
        }
        memset(a->row_acc, 0, sizeof(a->row_acc));
        a->row_n = 0;
    }
}

uint16_t rfscan_acc_hits(const rfscan_acc_t *a, uint8_t ch)
{
    if (!a || ch >= RFSCAN_CHANNELS) {
        return 0;
    }
    return a->counts[ch];
}

uint16_t rfscan_acc_denom(const rfscan_acc_t *a)
{
    return a ? a->filled : 0;
}

uint16_t rfscan_acc_permille(const rfscan_acc_t *a, uint8_t ch)
{
    if (!a || ch >= RFSCAN_CHANNELS || a->filled == 0) {
        return 0;
    }
    /* Rounded, not truncated: at a 100-sweep window one hit is 10 per-mille and
     * the difference between 0 and 10 is the difference between a channel that
     * is drawn and one that is not. */
    return (uint16_t)(((uint32_t)a->counts[ch] * 1000u + a->filled / 2u) / a->filled);
}

uint8_t rfscan_acc_peak(const rfscan_acc_t *a)
{
    if (!a) {
        return 0;
    }
    uint8_t peak = 0;
    for (uint8_t ch = 1; ch < RFSCAN_CHANNELS; ch++) {
        if (a->counts[ch] > a->counts[peak]) {
            peak = ch;
        }
    }
    return peak;
}

uint16_t rfscan_acc_max_permille(const rfscan_acc_t *a)
{
    return a ? rfscan_acc_permille(a, rfscan_acc_peak(a)) : 0;
}

bool rfscan_acc_last(const rfscan_acc_t *a, uint8_t ch)
{
    if (!a || ch >= RFSCAN_CHANNELS) {
        return false;
    }
    return bit_at(a->last, ch);
}

size_t rfscan_acc_rows(const rfscan_acc_t *a, uint8_t *dst, size_t max)
{
    if (!a || !dst || max == 0) {
        return 0;
    }
    const size_t n = a->row_filled < max ? a->row_filled : max;
    for (size_t i = 0; i < n; i++) {
        /* row_head is where the NEXT row goes, so the newest sits one before it
         * and i walks backwards from there. */
        const size_t src = (a->row_head + RFSCAN_ROWS - 1 - i) % RFSCAN_ROWS;
        memcpy(dst + i * RFSCAN_CHANNELS, a->rows[src], RFSCAN_CHANNELS);
    }
    return n;
}

const uint16_t RFSCAN_TOPS[RFSCAN_TOP_STEPS] = {100, 200, 500, 1000};

void rfscan_top_reset(rfscan_top_t *t)
{
    if (!t) {
        return;
    }
    t->step = 0;
    t->low = false;
    t->low_since = 0;
}

bool rfscan_top_follow(rfscan_top_t *t, uint16_t max_permille, uint16_t denom, uint32_t now_ms)
{
    if (!t || denom < RFSCAN_TOP_MIN_SWEEPS) {
        return false;
    }
    uint8_t want = 0;
    while (want + 1 < RFSCAN_TOP_STEPS && max_permille > RFSCAN_TOPS[want]) {
        want++;
    }
    if (want > t->step) {
        t->step = want;
        t->low = false;
        return true;
    }
    if (t->step == 0 || (uint32_t)max_permille * 5u > (uint32_t)RFSCAN_TOPS[t->step - 1] * 4u) {
        t->low = false;
        return false;
    }
    if (!t->low) {
        t->low = true;
        t->low_since = now_ms;
        return false;
    }
    /* Unsigned subtraction: right across the clock's wrap. */
    if (now_ms - t->low_since < RFSCAN_TOP_DOWN_MS) {
        return false;
    }
    t->step--;
    t->low = false;
    return true;
}

uint16_t rfscan_top_permille(const rfscan_top_t *t)
{
    return RFSCAN_TOPS[t && t->step < RFSCAN_TOP_STEPS ? t->step : 0];
}
