/*
 * os_power — screen power management.
 *
 * Auto-offs the display after a configurable idle timeout (to save power when
 * unused), unless an app holds a wake lock. Idle is measured from LVGL's own
 * input-inactivity time, so any touch resets it and a tap wakes the screen.
 * Timeout and brightness persist in NVS.
 */
#pragma once

#include <stdbool.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Screen-off timeout options offered in Settings (seconds; 0 = never). */
extern const int         OS_POWER_TIMEOUTS[];
extern const char *const OS_POWER_TIMEOUT_LABELS[];
extern const int         OS_POWER_TIMEOUT_COUNT;

/* Start the idle watchdog. Call once, after os_ui_init(). */
esp_err_t os_power_init(void);

/* Screen-off timeout in seconds (0 = never). Setter persists to NVS. */
void os_power_set_screen_timeout(int seconds);
int  os_power_screen_timeout(void);

/* Screen brightness 0..100. Setter applies immediately and persists to NVS. */
void os_power_set_brightness(int percent);
int  os_power_brightness(void);

/* The keyboard accessory's backlight, 0..100, remembered across a reboot AND
 * across the accessory being unplugged -- the level cannot live on a board that
 * can be taken away. os_power_kbd_apply() pushes it at the hardware and is a
 * no-op with nothing attached, so it is safe on a tick. Default 50: a backlight
 * that is off until somebody finds a slider reads as one that does not work. */
void os_power_set_kbd_backlight(int percent);
int  os_power_kbd_backlight(void);
void os_power_kbd_apply(void);

/* Per-app wake lock: while any lock is held the screen never auto-offs. An app
 * that must stay lit (camera preview, map navigation) takes one in on_create and
 * releases it in on_destroy. Reference-counted. */
/* THE IMU RUNS WHEN SOMEBODY IS ACTUALLY READING IT.
 *
 * The policy, in one place:
 *
 *   - screen off              -> asleep, always. A device in a pocket has
 *                                nothing to rotate and nobody looking at a
 *                                heading.
 *   - screen on, auto-rotate  -> awake. os_ui polls gravity continuously and
 *                                the whole point is that it reacts.
 *   - screen on, rotation lock-> awake only while an app holds it.
 *
 * That last line is the one that was missing: with rotation locked nothing in
 * the OS reads the accelerometer, and the sensor was still running whenever the
 * screen was. Compass and Level take a hold for as long as they are open.
 *
 * Holds nest; release what you hold. */
void os_power_imu_hold(void);
void os_power_imu_release(void);

void os_power_wake_lock(void);
void os_power_wake_unlock(void);

/* Force the screen on and reset the idle timer. */
void os_power_wake(void);
bool os_power_screen_is_on(void);

/* Called each time the screen turns back on (used to re-show the lock screen). */
void os_power_set_wake_cb(void (*cb)(void));

/* Called after the panel turns off, under the same UI ownership as wake. */
void os_power_set_sleep_cb(void (*cb)(void));

/* Start watching the power button: short press toggles the screen, long press
 * opens the power menu. V2/AIR use the driver's GPIO 11, active-low. On V1
 * the pin is still unknown: it logs and returns until the schematic confirms
 * it, rather than polling an unconfirmed pin. A no-op in the simulator. */
void os_power_button_start(void);

#ifdef __cplusplus
}
#endif
