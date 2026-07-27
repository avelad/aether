/*
 * alarm_sched — when does the next alarm go off?
 *
 * Pure C: no LVGL, no ESP-IDF, no clock of its own, so it is host-tested next to
 * calc_engine, conv_engine, cal_dates and chrono. The caller supplies the
 * current wall-clock instant; this decides how long until each alarm is due.
 *
 * All the sharp edges of an alarm clock live here, which is exactly why it is
 * separated from the service that owns the timer and the app that draws it:
 *
 *   - a Monday-only alarm evaluated one minute AFTER it rang is due next Monday,
 *     not in one minute;
 *   - an alarm evaluated at exactly its own time is due NEXT time, never now —
 *     otherwise the service that recomputes immediately after firing would fire
 *     it again, forever;
 *   - a repeating alarm crossing Saturday into Sunday wraps the weekday mask;
 *   - a one-shot alarm is due today if its time is still ahead, tomorrow if not.
 *
 * Everything is local time. Daylight-saving transitions are the caller's
 * problem: it passes in whatever the system clock says the local weekday and
 * time are, so an alarm set for 02:30 on a night that has no 02:30 will land
 * wherever the platform's clock lands. That is the same answer a phone gives.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ALARM_MAX        24
#define ALARM_LABEL_MAX  32

/* Weekday bits. Sunday is bit 0, matching struct tm's tm_wday, so no mapping
 * table stands between this and the platform clock. */
#define ALARM_SUN  (1u << 0)
#define ALARM_MON  (1u << 1)
#define ALARM_TUE  (1u << 2)
#define ALARM_WED  (1u << 3)
#define ALARM_THU  (1u << 4)
#define ALARM_FRI  (1u << 5)
#define ALARM_SAT  (1u << 6)
#define ALARM_EVERY_DAY  0x7Fu
#define ALARM_WEEKDAYS   (ALARM_MON | ALARM_TUE | ALARM_WED | ALARM_THU | ALARM_FRI)
#define ALARM_WEEKENDS   (ALARM_SUN | ALARM_SAT)

typedef struct {
    uint8_t hour;                    /* 0-23                                  */
    uint8_t minute;                  /* 0-59                                  */
    uint8_t days;                    /* weekday mask; 0 = fires once, then off */
    bool    enabled;
    bool    vibrate;                 /* buzz as well as ring, per alarm        */
    char    label[ALARM_LABEL_MAX];  /* may be empty; the UI shows a default   */
} alarm_t;

/* The instant an alarm is measured against. Straight out of localtime(): wday
 * 0-6 with Sunday 0, and the time of day. */
typedef struct {
    int wday;    /* 0 = Sunday */
    int hour;
    int minute;
    int second;
} alarm_now_t;

/* Seconds until `a` next rings, counting from `now`.
 *
 * Always STRICTLY positive: an alarm evaluated at its own time is due next
 * time round, never immediately. Returns -1 when it will never ring — it is
 * disabled, or the record is malformed (hour > 23, minute > 59).
 *
 * A repeating alarm can be at most one week out (604800 s). A one-shot is at
 * most one day out (86400 s). */
int32_t alarm_seconds_until(const alarm_t *a, const alarm_now_t *now);

/* The soonest of `count` alarms. Returns the seconds, and writes the winning
 * index to *which (-1 when nothing is due). Ties go to the lowest index, so the
 * result is stable rather than depending on array order luck. */
int32_t alarm_next_due(const alarm_t *list, int count, const alarm_now_t *now,
                       int *which);

/* True if this alarm should switch itself off after ringing — a one-shot has no
 * next occurrence to wait for, a repeating one does. */
bool alarm_is_one_shot(const alarm_t *a);

/* Snooze: seconds until a re-arm `minutes` from now. Kept here so the service
 * and the UI cannot disagree about it. */
int32_t alarm_snooze_seconds(int minutes);

#ifdef __cplusplus
}
#endif
