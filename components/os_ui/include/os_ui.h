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
void os_ui_lock(void);
void os_ui_unlock(void);

/* The active LVGL display, or NULL before os_ui_init(). */
lv_display_t *os_ui_display(void);

/* Display rotation. `mode` is -1 (auto, from the accelerometer) or a fixed angle
 * 0/90/180/270. Persisted in NVS. NOTE: 90/270 flush + touch-transform still need
 * checking on hardware (ARCHITECTURE §13). */
void os_ui_set_rotation_mode(int mode);
int  os_ui_rotation_mode(void);

/* Rotation lock for the control center: locked = a fixed angle (not Auto).
 * Toggling locks to the current orientation, or returns to Auto. */
bool os_ui_rotation_locked(void);
void os_ui_toggle_rotation_lock(void);

#ifdef __cplusplus
}
#endif
