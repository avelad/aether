/*
 * os_haptic — the policy layer over the actuator.
 *
 * Effects are silent when the ringer is in Silent, and keystroke feedback has
 * its own switch so a buzzing keyboard can be turned off without losing
 * notification buzzes.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void os_haptic_init(void);
bool os_haptic_available(void);

/* Effects. Each is a no-op when policy says so. */
void os_haptic_tick(void);    /* a keystroke */
void os_haptic_click(void);   /* a deliberate action */
void os_haptic_alert(void);   /* a notification */

/* From here on, a click at every tap that something answers, whichever app draws
 * it. No app asks for one after a tap: it says so only for what is not a tap (a
 * long press, a result that arrives). Once, with the touch device created. */
void os_haptic_watch_taps(void);

/* Preferences, persisted. */
bool os_haptic_enabled(void);          /* master switch */
void os_haptic_set_enabled(bool on);
bool os_haptic_keys_enabled(void);     /* feedback while typing */
void os_haptic_set_keys_enabled(bool on);
int os_haptic_strength(void);         /* 0-100 */
void os_haptic_set_strength(int pct);

#ifdef __cplusplus
}
#endif
