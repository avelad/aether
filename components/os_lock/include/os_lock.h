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
void os_lock_set_pin(const char *pin);    /* NULL/"" clears the PIN */

#ifdef __cplusplus
}
#endif
