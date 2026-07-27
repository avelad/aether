/*
 * svc_alarms — the alarm clock itself, with no UI attached.
 *
 * It lives outside app_alarms for the same reason svc_timer lives outside
 * app_timer: "wake me at 06:45" only means anything if you can leave the app,
 * and apps are torn down when closed. The app edits records and draws them;
 * this owns the schedule, the ringing, and the store.
 *
 * Records live on the internal LittleFS partition (os_store), never on the
 * microSD — an alarm that vanishes when you pull the card is not an alarm.
 *
 * Timing comes from the WALL CLOCK, which is the opposite of svc_timer's
 * choice and deliberately so: a countdown must not care that SNTP nudged the
 * clock, while an alarm set for 06:45 must fire at 06:45 whatever the clock has
 * been through. The service recomputes on every clock change and at every
 * midnight, because the weekday it was reasoning about has moved.
 *
 * WHAT THIS DOES NOT DO: fire while the device is off. There is no sleep
 * support anywhere in this firmware, so the honest promise is "rings while
 * powered" — the screen may be off or locked, the device may not be. The
 * PCF8563's hardware alarm is armed alongside as a backstop and as the wiring a
 * future sleep-wake path would need; it does not change that promise today.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "alarm_sched.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Start the worker: load the records, arm the next one. Call once at boot,
 * after os_store, os_notify and os_audio. */
void svc_alarms_init(void);

/* --- the records ---
 * The service owns the array; the app reads and edits through these so there is
 * exactly one copy and one writer to the store. */
int  svc_alarms_count(void);
bool svc_alarms_get(int index, alarm_t *out);

/* Add / replace / remove. Each rewrites the store atomically and recomputes the
 * schedule. add returns the new index, or -1 when full (ALARM_MAX). */
int  svc_alarms_add(const alarm_t *a);
bool svc_alarms_set(int index, const alarm_t *a);
bool svc_alarms_remove(int index);
bool svc_alarms_set_enabled(int index, bool on);

/* Seconds until the next alarm rings, or -1 when none will. For the app's
 * "next alarm in 8 h" line and for Settings. */
int32_t svc_alarms_next_in(void);
/* Which one that is, or -1. */
int     svc_alarms_next_index(void);

/* --- ringing --- */

/* True while an alarm is going off. The shell polls this to raise the
 * full-screen alert over whatever is on the display, including the lock. */
bool svc_alarms_is_ringing(void);
/* Which alarm is ringing, or -1. */
int  svc_alarms_ringing_index(void);

/* Stop it. `snooze` re-arms for the configured snooze minutes; `dismiss` lets
 * the schedule move on to the next occurrence (and switches a one-shot off). */
void svc_alarms_snooze(void);
void svc_alarms_dismiss(void);

/* Snooze length in minutes, persisted. */
int  svc_alarms_snooze_minutes(void);
void svc_alarms_set_snooze_minutes(int minutes);

/* Called by the shell when it has raised the alert UI, so the service knows the
 * user has been shown something and need not keep asking. */
void svc_alarms_set_ring_cb(void (*cb)(void));

#ifdef __cplusplus
}
#endif
