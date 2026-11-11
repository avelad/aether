/*
 * os_lock — the lock screen. ALWAYS there; what is optional is the PIN.
 *
 * Making it switchable off would turn "is the screen locked" into a question
 * with three answers instead of two and leave every caller to handle a device
 * that simply never locks. A screen that wakes straight into whatever
 * app was open is also the wrong default for something carried in a pocket.
 *
 * Waking always shows the information screen. Swipe up to get in: a configured
 * PIN opens a separate keypad first. Sleep cancels any PIN attempt and returns
 * to the information screen. Setting a PIN is optional; locking is not.
 */
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Load prefs, register the wake hook, and lock now. Call after the
 * shell is up (os_core_start). */
void os_lock_init(void);

void os_lock_lock(void);     /* show/reset to the information screen */
void os_lock_unlock(void);
bool os_lock_is_locked(void);

bool os_lock_has_pin(void);
/* True when `pin` matches the stored one, or when no PIN is set. Needed so
 * clearing the PIN can ask for it -- a PIN you can remove without knowing it
 * is not a PIN. */
bool os_lock_check_pin(const char *pin);
/* NULL/"" clears the PIN. Failure preserves the active PIN. */
bool os_lock_set_pin(const char *pin);

/* Told when the screen is unlocked.
 *
 * Registered rather than called directly, for the reason every other seam in
 * this codebase is: os_lock has no business knowing that a calendar exists,
 * and the thing that wants to know has to work with its app closed. Optional —
 * the OS runs with nobody listening.
 *
 * The listener is optional, not the lock. Called on a real locked -> unlocked
 * transition, after releasing the UI lock. */
void os_lock_set_unlock_notifier(void (*fn)(void));

#ifdef __cplusplus
}
#endif
