/*
 * spec_acc — the arithmetic behind the sub-GHz spectrum.
 *
 * The CC1101 gives what the nRF24 cannot: a received signal strength in dBm
 * for every step. So unlike rfscan_acc this keeps POWER, and three readings of
 * it, each answering a different question:
 *
 * - the LAST sweep: what is on the air now;
 * - the MAXIMUM over a window of rows: what was there a moment ago -- a remote
 *   is a burst of a few hundred milliseconds, and a sweep that missed it must
 *   not mean it never happened;
 * - the FLOOR each step learns: what is always there. A cellular downlink at
 *   925 MHz is the floor of its step, not a signal (measured on V1, 2026-10-06:
 *   one shared floor reported fourteen "signals" in a quiet room).
 *
 * THE WINDOW IS EXACT, AS IN rfscan_acc. The maximum is taken over the rows
 * still in the ring, never decayed: a decaying hold leaves a shadow nobody can
 * tell from a weak emitter. A ROW is the per-step maximum over `row_sweeps`
 * sweeps, which is also what the waterfall draws -- a burst caught by one
 * sweep of the row still lights the row.
 *
 * THE FLOOR follows the analyser's rules (board_subghz.cpp), so the two screens
 * agree on what counts: down at once to a quieter reading, up slowly; a reading
 * 12 dB above it -- or three times the step's usual wobble, if that is more --
 * is a hit and does not teach the floor, so a remote held down does not become
 * what it is measured against.
 *
 * No LVGL, no ESP-IDF: the board folds sweeps in, the app reads numbers out,
 * and test/host/test_spec_acc.c checks the window against a brute-force recount.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The extended 750 kHz panorama has 532 steps including band edges. */
#define SPEC_STEPS_MAX 576
#define SPEC_ROWS      160
/* A cell nothing has been measured into. Below any reading the chip can give
 * (its floor is about -110), so a maximum over it is the reading itself. */
#define SPEC_NONE      (-128)

#define SPEC_MARGIN_DB 12.0f

typedef struct {
    uint16_t n;             /* steps */
    uint8_t  row_sweeps;    /* sweeps folded into one row */
    uint8_t  in_row;        /* sweeps folded into the row being built */
    uint16_t head;          /* the next row slot */
    uint16_t rows_done;     /* completed rows, up to SPEC_ROWS */
    uint32_t sweeps;

    int8_t  *rows;          /* SPEC_ROWS * n, caller's buffer (PSRAM) */
    int8_t   cur[SPEC_STEPS_MAX];     /* the row being built */
    int8_t   last[SPEC_STEPS_MAX];    /* the last sweep */
    float    floor_[SPEC_STEPS_MAX];  /* SPEC_NONE until first read */
    float    wobble[SPEC_STEPS_MAX];  /* mean distance from the floor */
} spec_acc_t;

/* `rows` must hold SPEC_ROWS * n bytes. n is clamped to SPEC_STEPS_MAX and
 * row_sweeps to at least 1. */
void spec_acc_init(spec_acc_t *a, uint16_t n, uint8_t row_sweeps, int8_t *rows);

/* Fold one sweep in: n readings in dBm, or <= SPEC_NONE for a step that gave no
 * reading. */
void spec_acc_push(spec_acc_t *a, const float *dbm);

/* The maximum at step i over the last `win_rows` completed rows plus the row
 * being built. SPEC_NONE when nothing has been read there. */
int8_t spec_acc_max(const spec_acc_t *a, uint16_t i, uint16_t win_rows);

/* The step with the highest windowed maximum; 0 when nothing has been read. */
uint16_t spec_acc_peak(const spec_acc_t *a, uint16_t win_rows);

/* True when a reading `dbm` at step i stands out from that step's floor. */
bool spec_acc_is_hit(const spec_acc_t *a, uint16_t i, float dbm);

/* Copy up to `max` completed rows, NEWEST FIRST, n bytes each. */
size_t spec_acc_rows(const spec_acc_t *a, int8_t *dst, size_t max);

#ifdef __cplusplus
}
#endif
