/*
 * PULSES: level runs from a radio cut into bursts behind a squelch -- private
 * to os_rf, plain C, tested on the host (test/host/test_os_rf.c).
 *
 * A radio's demodulator has no squelch of its own: with no carrier the OOK
 * slicer cuts noise into runs and the FSK one toggles at random, thousands of
 * runs a second. So a burst opens on signal strength, not on runs: when the
 * RSSI the radio reads climbs `squelch_db` above the floor this file learns,
 * the runs just before it (the signal's first edges come before its strength
 * is read) and those after go into the burst. It closes on a quiet run of
 * `gap_us` (an OOK silence) or once the RSSI has stayed under the threshold
 * for `gap_us` of runs (FSK, where noise never goes quiet).
 *
 * The floor follows the RSSI down at once and climbs back 1 dB a second while
 * no burst is open: a floor that only falls is pinned by one low reading, and
 * every burst after it opens on noise.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OS_RF_PULSES_PRE 128          /* runs kept from before the squelch opens */
#define OS_RF_PULSES_GAP_DEFAULT 10000u
#define OS_RF_PULSES_SQUELCH_DEFAULT 8u
#define OS_RF_PULSES_MAX_DEFAULT 4096u
#define OS_RF_PULSES_RISE_DB_S 1.0f   /* the floor's climb while idle */
#define OS_RF_PULSES_NO_RSSI (-127.0f) /* what a radio reads before it has a value */

/* A burst, or a piece of one (more: it goes on in the next). */
typedef void (*os_rf_pulses_emit)(const int32_t *runs, uint32_t n, bool more, float rssi_peak,
    float noise, int64_t t_us, void *ctx);

typedef struct {
    /* settings */
    uint32_t gap_us;
    float squelch_db;
    uint32_t min_us;
    uint32_t max_runs;
    int32_t *buf; /* max_runs, the caller's */
    os_rf_pulses_emit emit;
    void *ctx;

    /* the run being put together: equal levels merged, short ones absorbed */
    bool pend;
    bool pend_taken;   /* pend_run is a quiet already handed to take() */
    int32_t pend_run;

    /* the burst */
    bool open;
    uint32_t n;
    float peak;
    float noise;
    int64_t t_first;
    uint32_t quiet_us;

    int32_t pre[OS_RF_PULSES_PRE];
    uint32_t pre_head, pre_count;

    bool floor_set;
    float floor;
    int64_t floor_us;
    int64_t last_us; /* when the last run came */
} os_rf_pulses_t;

/* gap_us, squelch_db, min_us and max_runs are already checked (0 = default
 * where the API has one); buf holds max_runs. */
void os_rf_pulses_init(os_rf_pulses_t *p, uint32_t gap_us, uint32_t squelch_db, uint32_t min_us,
    uint32_t max_runs, int32_t *buf, os_rf_pulses_emit emit, void *ctx);
/* One run (signed us, positive = carrier on / upper tone), with the radio's
 * latest RSSI in dBm (OS_RF_PULSES_NO_RSSI when it has none) and the time. */
void os_rf_pulses_feed(os_rf_pulses_t *p, int32_t run, float rssi, int64_t now_us);
/* No runs for a while: a burst whose radio went quiet without saying so is
 * closed once gap_us has gone by since its last run. Call it on every poll. */
void os_rf_pulses_tick(os_rf_pulses_t *p, int64_t now_us);
/* The burst open now, if any, out; the next run starts afresh (a retune). */
void os_rf_pulses_flush(os_rf_pulses_t *p);

#ifdef __cplusplus
}
#endif
