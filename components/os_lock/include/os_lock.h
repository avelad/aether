/*
 * os_lock — the lock screen. Optional (chosen at first-boot, changeable in
 * Settings). Swipe up to unlock, or enter a numeric PIN if one is set. Re-locks
 * whenever the screen wakes from auto-off. State + PIN persist in NVS.
 */
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Load prefs, register the wake hook, and lock now if enabled. Call after the
 * shell is up (os_core_start). */
void os_lock_init(void);

void os_lock_lock(void);     /* show the lock screen (if enabled) */
void os_lock_unlock(void);
bool os_lock_is_locked(void);

bool os_lock_enabled(void);
void os_lock_set_enabled(bool enabled);   /* persist; lock/unlock accordingly */

bool os_lock_has_pin(void);
/* True when `pin` matches the stored one, or when no PIN is set. Needed so
 * turning the lock off can ask for it -- a lock you can switch off without
 * knowing the PIN is not a lock. */
bool os_lock_check_pin(const char *pin);
void os_lock_set_pin(const char *pin);    /* NULL/"" clears the PIN */

/* Told when the screen is unlocked.
 *
 * Registered rather than called directly, for the reason every other seam in
 * this codebase is: os_lock has no business knowing that a calendar exists,
 * and the thing that wants to know has to work with its app closed. Optional —
 * the OS runs with nobody listening.
 *
 * Note for whoever uses it: the lock screen is OPTIONAL. On a device with it
 * switched off this never fires, so anything that depends on it needs a second
 * way in. */
void os_lock_set_unlock_notifier(void (*fn)(void));

#ifdef __cplusplus
}
#endif
