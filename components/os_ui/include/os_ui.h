/*
 * os_ui — LVGL bring-up and the UI task for Aether.
 *
 * Hand-rolled LVGL port over the board display/touch primitives (the LILYGO
 * `common_lvgl` pattern): a partial-render buffer in PSRAM, flush via
 * board_screen_flush(), and flush-ready driven by the MIPI-DSI panel's
 * on_color_trans_done event. LVGL runs on its own task; anything touching LVGL
 * from another task must hold os_ui_lock().
 */
#pragma once

#include "esp_err.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Initialize LVGL on the board panel + touch and start the UI task. Call once,
 * after board_init(). */
esp_err_t os_ui_init(void);

/* Guard every lv_* call made outside the LVGL task with this lock. */
/* Stop the auto-rotate poll from touching the IMU.
 *
 * The accelerometer is on I2C port 2 (GPIO 20/21) and so is the camera's
 * SCCB, so a 700 ms poll lands in the middle of esp_video's sensor detection
 * often enough to matter. The camera app locks rotation while it is open in
 * any case, so nothing is lost by holding the poll for that time. */
void os_ui_rotation_poll_pause(bool pause);

/* Hold the display at one angle for as long as a screen needs it, WITHOUT
 * touching the user's stored preference -- os_ui_set_rotation_mode() writes to
 * NVS, which is right for a setting and wrong for an app that wants to be held
 * sideways while it is open. Clearing restores whatever the preference was. */
void os_ui_rotation_override(int deg);
void os_ui_rotation_override_clear(void);

void os_ui_lock(void);
void os_ui_unlock(void);

/* The active LVGL display, or NULL before os_ui_init(). */
lv_display_t *os_ui_display(void);

/* Display rotation. `mode` is -1 (auto, from the accelerometer) or a fixed angle
 * 0/90/180/270. Persisted in NVS. NOTE: 90/270 flush + touch-transform still need
 * checking on hardware (ARCHITECTURE §13). */
void os_ui_set_rotation_mode(int mode);
int  os_ui_rotation_mode(void);

/* The angle the display is ACTUALLY at right now, which is not the same as
 * the mode: auto resolves to an angle, and an override replaces it. Anything
 * that has to undo the screen's rotation -- the camera's 2D transform -- must
 * ask this rather than assume. */
int  os_ui_rotation_applied(void);

/* Rotation lock for the control center: locked = a fixed angle (not Auto).
 * Toggling locks to the current orientation, or returns to Auto. */
bool os_ui_rotation_locked(void);
void os_ui_toggle_rotation_lock(void);

/* THE TOUCH THAT WAKES THE SCREEN MUST NOT ALSO PRESS SOMETHING.
 *
 * os_power notices a wake by watching LVGL's inactivity timer, which only moves
 * once LVGL has already delivered the press -- so by the time the screen comes
 * back, the tap has landed on whatever was underneath. The lock screen appeared
 * and something behind it had already been operated.
 *
 * Gating is therefore done here, in the read callback, where the touch is seen
 * first. While gated, LVGL is told the panel is untouched and the activity
 * callback is fired instead; os_power turns the screen on from that. The press
 * stays swallowed until the finger actually lifts, so ungating mid-press cannot
 * deliver the second half of the same tap. */
void os_ui_gate_input(bool gate);

/* Called (from the LVGL task) when a touch arrives while input is gated. */
void os_ui_set_activity_cb(void (*fn)(void));

/* Run `fn` once, on the LVGL task, AFTER the next full refresh has finished.
 *
 * For work that must happen with the screen already drawn but which cannot be
 * done from inside lv_timer_handler() -- lighting the panel after the lock
 * screen exists, say. Calling lv_refr_now() for that instead re-enters LVGL's
 * refresh from within its own handler and hangs the UI, which is how the screen
 * froze on wake. */
void os_ui_after_refresh(void (*fn)(void));

#ifdef __cplusplus
}
#endif
