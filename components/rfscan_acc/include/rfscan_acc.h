/*
 * rfscan_acc — the arithmetic behind the 2.4 GHz scan.
 *
 * No LVGL, no ESP-IDF, no hardware: the board layer folds sweeps in, the app
 * reads numbers out, and test/host/test_rfscan_acc.c checks the numbers against
 * a brute-force recount. It exists as its own component for that last reason
 * (APP-PATTERN §7) -- a sliding window that drifts by one is invisible on a
 * screen and obvious in a test.
 *
 * TWO THINGS IT OWNS, AND THEY KEEP DIFFERENT TIME.
 *
 * 1. THE WINDOW is an EXACT sliding count over the last N sweeps, not a decayed
 *    average. A ring of packed sweeps is what makes it exact: folding a sweep in
 *    subtracts the one falling out of the other end, so the count is always the
 *    true number of hits among exactly the sweeps still in the window. An EWMA
 *    was the obvious cheaper choice and was rejected -- it never quite forgets,
 *    so a microwave that ran for a minute leaves a shadow for a minute more,
 *    and nobody can tell that shadow from a weak continuous emitter.
 *
 * 2. THE WATERFALL keeps rows, and a row is RFSCAN_ROW_SWEEPS sweeps folded
 *    together. That number is not a detail. A single sweep gives ONE BIT per
 *    channel -- the RPD has no more to give -- so a row per sweep can only ever
 *    be black or white, and the thermal palette would have nothing to say.
 *
 *    IT WAS 32, AND LOOKING AT IT SAID OTHERWISE. The absolute ceiling is 100
 *    per-mille (board.h says why), which at 32 sweeps a row is 3.2 hits: a
 *    nine-step ramp compressed into three, so a busy channel speckled between
 *    dark blue, green and white from one row to the next and the picture read
 *    as noise. At 64 the ceiling is 6.4 hits and the ramp has something to
 *    land on. The cost is time resolution -- a row is twice the seconds -- and
 *    that is the trade the measurement forced.
 *
 * OCCUPANCY IS PER-MILLE, not percent. Measured on hardware, a genuinely busy
 * Wi-Fi channel sits near 65/1000: a 60 us dwell inside a ~60 ms sweep listens
 * to each channel about a tenth of a percent of the time, so percent as an
 * integer would round almost the whole real world to zero.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 2400 MHz + channel, 1 MHz per step, exactly as RF_CH addresses them. */
#define RFSCAN_CHANNELS    126
#define RFSCAN_BYTES       ((RFSCAN_CHANNELS + 7) / 8)

/* The longest window offered, and the reason the ring is sized as it is. */
#define RFSCAN_WIN_MAX     1000
#define RFSCAN_WIN_DEFAULT 100

/* Sweeps folded into one waterfall row, and rows kept. 256 rows of 64 sweeps
 * at the measured ~16 Hz is about seventeen minutes of history -- more than any
 * screen shows, which is deliberate: the app decides how many rows it has the
 * pixels for and this only has to be the larger number. */
#define RFSCAN_ROW_SWEEPS  64
#define RFSCAN_ROWS        256

/* ~48 KB. It belongs in PSRAM -- the board layer allocates it there, because a
 * few tens of KB of internal .bss is what starves the boot DMA pool. */
typedef struct {
    uint8_t  ring[RFSCAN_WIN_MAX][RFSCAN_BYTES];
    uint16_t counts[RFSCAN_CHANNELS];
    uint16_t window;
    uint16_t filled;
    uint16_t head;
    uint32_t total;

    uint8_t  rows[RFSCAN_ROWS][RFSCAN_CHANNELS];
    uint16_t row_head;      /* next row to write; newest is row_head - 1 */
    uint16_t row_filled;
    uint8_t  row_acc[RFSCAN_CHANNELS];
    uint8_t  row_n;

    uint8_t  last[RFSCAN_BYTES];
} rfscan_acc_t;

/* `window` is clamped to 1..RFSCAN_WIN_MAX. */
void rfscan_acc_init(rfscan_acc_t *a, uint16_t window);

/* Changing the window CLEARS the history. The ring's layout is indexed modulo
 * the window, so keeping the previous contents would mean reading sweeps back in an
 * order they were not written in -- a graph that lies quietly. */
void rfscan_acc_set_window(rfscan_acc_t *a, uint16_t window);
void rfscan_acc_clear(rfscan_acc_t *a);

/* Fold one sweep in. `bits` holds RFSCAN_CHANNELS bits, channel 0 in bit 0 of
 * byte 0. */
void rfscan_acc_push(rfscan_acc_t *a, const uint8_t *bits);

/* Hits for this channel among the sweeps in the window, and the window's own
 * denominator (which is short of `window` until the ring has filled once). */
uint16_t rfscan_acc_hits(const rfscan_acc_t *a, uint8_t ch);
uint16_t rfscan_acc_denom(const rfscan_acc_t *a);

/* Occupancy, 0..1000. Zero while nothing has been folded in yet. */
uint16_t rfscan_acc_permille(const rfscan_acc_t *a, uint8_t ch);

/* The busiest channel in the window; the lowest-numbered one on a tie, so a
 * flat spectrum does not make the readout flicker between equals. */
uint8_t rfscan_acc_peak(const rfscan_acc_t *a);

/* The highest occupancy in the window, which is what an auto-ranged colour
 * scale divides by. */
uint16_t rfscan_acc_max_permille(const rfscan_acc_t *a);

/* Was this channel occupied in the most recent sweep? The bars view draws this
 * as a cap above the average, because "busy right now" and "busy lately" are
 * different questions and only one of them is the average. */
bool rfscan_acc_last(const rfscan_acc_t *a, uint8_t ch);

/* Copy up to `max` waterfall rows into `dst`, NEWEST FIRST, RFSCAN_CHANNELS
 * bytes per row, each cell 0..RFSCAN_ROW_SWEEPS. Returns the rows copied. */
size_t rfscan_acc_rows(const rfscan_acc_t *a, uint8_t *dst, size_t max);

/* --- the absolute colour scale's top --------------------------------------
 *
 * A fixed top clips a crowded band into identical full bars, so the absolute
 * scale STEPS: its top is the first of RFSCAN_TOPS that holds the window's
 * busiest channel. It climbs at once and comes down one step only after the
 * busiest has stayed at or under 80 % of the step below for
 * RFSCAN_TOP_DOWN_MS, so one burst does not make the picture breathe. */
#define RFSCAN_TOP_STEPS   4
#define RFSCAN_TOP_DOWN_MS 10000u
/* A window of fewer sweeps is not followed: one hit in the first five reads
 * as 20 %, and a top that climbed on it would take 20 s to come back down
 * (measured on V1: 50 % over a band whose busiest channel was 11-15 %). */
#define RFSCAN_TOP_MIN_SWEEPS 50u
extern const uint16_t RFSCAN_TOPS[RFSCAN_TOP_STEPS];   /* 100, 200, 500, 1000 per-mille */

typedef struct {
    uint8_t  step;       /* index into RFSCAN_TOPS */
    bool     low;        /* the busiest fits the step below...    */
    uint32_t low_since;  /* ...since this time, in ms             */
} rfscan_top_t;

/* Back to the bottom step: a new history (start, window, threshold). */
void rfscan_top_reset(rfscan_top_t *t);
/* Follow the window's busiest channel, over `denom` sweeps, at `now_ms` (a
 * wrapping millisecond clock). Returns true when the top moved. */
bool rfscan_top_follow(rfscan_top_t *t, uint16_t max_permille, uint16_t denom, uint32_t now_ms);
uint16_t rfscan_top_permille(const rfscan_top_t *t);

#ifdef __cplusplus
}
#endif
