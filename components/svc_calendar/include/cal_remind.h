/*
 * Which reminders are due, and what has already been said about each.
 *
 * Plain C over ical: no clock, no notifications. The service passes the local
 * time in and posts what comes out (test/host/test_cal_remind.c).
 *
 * A reminder is due from its moment until CAL_REMIND_GRACE_MIN later; one that
 * is older is never said. Several can be showing at once, each followed until
 * the same grace after its event starts.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "ical.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CAL_REMIND_GRACE_MIN 60
#define CAL_REMIND_MAX       16

typedef struct {
    uint32_t event;  /* hash of the uid */
    long start;      /* of this occurrence, in minutes since 1970, local time */
    int phrase;
    bool used;
} cal_remind_live_t;

typedef struct {
    cal_remind_live_t live[CAL_REMIND_MAX];
} cal_remind_t;

typedef struct {
    const ical_event_t *event;
    ical_dt_t start;  /* of this occurrence */
    int minutes;      /* until it starts, negative once it has */
    int days;         /* from today to its day */
    uint32_t id;      /* the same for every call about this occurrence */
    bool fresh;       /* the first time: otherwise only the words changed */
} cal_reminder_t;

/* Call once a minute. `say` gets every reminder that has just come due and every
 * one showing whose words would now read differently. Returns how many calls. */
int cal_remind_step(cal_remind_t *s, const ical_event_t *events, int count, long now_min,
    void (*say)(const cal_reminder_t *r));

#ifdef __cplusplus
}
#endif
