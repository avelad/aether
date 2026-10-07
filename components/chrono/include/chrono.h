/*
 * chrono — elapsed-time formatting and lap statistics.
 *
 * Pure C, shared by the Stopwatch and the Timer, and host-tested. Small, but
 * the rollovers are exactly the sort of thing that stays wrong for a year
 * before anyone notices: 59.999 s must not print as 60, and an hour must
 * appear without stealing the minutes' place.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Format `ms` as MM:SS,cc — or H:MM:SS,cc once it passes an hour, because a
 * stopwatch that hides the hour is lying. `dec` is the decimal separator, which
 * the UI language picks. Negative input clamps to zero.
 *
 * With `hundredths` false the fraction is dropped: a countdown whose last two
 * digits blur is harder to read, not more precise. */
void chrono_format(int64_t ms, char *buf, size_t n, char dec, bool hundredths);

/* Round `ms` up to whole seconds. A countdown showing 0 for the last 999 ms
 * feels broken, so the display ceils while the deadline itself does not. */
int64_t chrono_ceil_seconds(int64_t ms);

/* Indices of the fastest and slowest laps, or -1 each when fewer than three
 * laps exist — with two, "fastest" and "slowest" is just a comparison and
 * colouring both says nothing. Ties keep the earliest lap. */
void chrono_lap_extremes(const int64_t *laps, int count, int *best, int *worst);

/* Wall-clock time of day `ms` from now, as "HH:MM", for the Timer's "finishes
 * at" line. `now_h`/`now_m` are the current hour and minute; the result wraps
 * past midnight. This is the one place a wall clock is right: it is a statement
 * about the day, not a measurement. */
void chrono_end_time(int now_h, int now_m, int64_t ms, char *buf, size_t n,
                     bool clock24);

/* A duration as the Timer's rollers set it: "5 min", "1 h 30 min", "45 s",
 * "2 min 30 s". Zero parts are left out, so a five-minute timer does not read
 * "0 h 5 min 0 s"; nothing at all reads "0 s". The units are the rollers' own,
 * which are the same in every language this OS speaks. */
void chrono_duration(int64_t seconds, char *buf, size_t n);

#ifdef __cplusplus
}
#endif
