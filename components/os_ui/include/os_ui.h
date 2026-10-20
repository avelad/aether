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
#include "board.h"
#ifndef AETHER_SIM
#include "sdkconfig.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* THE PANEL DECIDES WHAT BLACK IS.
 *
 * On the AMOLED a black pixel is a pixel that is off: true black costs nothing
 * and is the deepest contrast the panel has. On the TFT the backlight is lit
 * behind every pixel whatever its value, and the near-black the shell has
 * always used reads softer there. So the shell's own surfaces -- the screen,
 * the view roots, the status and navigation bars -- ask the panel rather than
 * carrying one hex value. Apps whose roots are transparent inherit it. */
static inline bool os_ui_panel_amoled(void)
{
    const board_info_t *b = board_info();
    return b != NULL && b->panel == BOARD_PANEL_AMOLED;
}
/* THE V1 TFT HAS A FRONT CAMERA IN THE GLASS.
 *
 * A punch hole, centred on the short edge that is the top in portrait. Only
 * the V1 with the HI8561 TFT is known to have it; V2 and AIR are unknown, so
 * they stay off until somebody looks at one. The simulator carries it so the
 * TFT run (`--panel tft`) shows the same layout.
 *
 * Geometry in the panel's native portrait pixels, MEASURED FROM A PHOTO of the
 * lock screen (V1, 2026-10-19) against the panel's 540 px width: ring of
 * about 62 px, centre (270, 47), so its lower edge sits near y = 78. Not a
 * gauge measurement; adjust here, once, if one is ever made.
 *
 * Portrait: the status bar grows to OS_CUTOUT_SAFE_TOP and splits into two
 * ears either side of the hole; full-screen views start below it.
 * Landscape (only 90°, rail on the right): the hole sits in the middle of the
 * rail, so home moves to the rail's lower end. */
#if defined(AETHER_SIM) || \
    !(defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2) || \
      defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR))
#define OS_CAMERA_CUTOUT_SUPPORTED 1
#else
#define OS_CAMERA_CUTOUT_SUPPORTED 0
#endif

#define OS_CUTOUT_CX        270   /* centre, native portrait px */
#define OS_CUTOUT_CY         47
#define OS_CUTOUT_D          62   /* ring included */
#define OS_CUTOUT_SAFE_TOP   88   /* lower edge + 10 px */
#define OS_CUTOUT_CLEAR      16   /* kept free either side of the ring */

/* True on a device whose glass has the hole, whatever the orientation. */
static inline bool os_ui_camera_cutout(void)
{
#if OS_CAMERA_CUTOUT_SUPPORTED
    const board_info_t *b = board_info();
    return b != NULL && b->panel == BOARD_PANEL_TFT;
#else
    return false;
#endif
}

/* What a view that draws from the very top of the screen has to leave clear:
 * the hole's safe top in portrait, 0 sideways or without a hole. */
static inline int32_t os_ui_cutout_top(void)
{
    const bool wide = lv_display_get_horizontal_resolution(NULL) >
                      lv_display_get_vertical_resolution(NULL);
    return (!wide && os_ui_camera_cutout()) ? OS_CUTOUT_SAFE_TOP : 0;
}

static inline uint32_t os_ui_color_bg(void)  { return os_ui_panel_amoled() ? 0x000000 : 0x0e1116; }
static inline uint32_t os_ui_color_bar(void) { return os_ui_panel_amoled() ? 0x000000 : 0x0b0e12; }
static inline uint32_t os_ui_color_nav(void) { return os_ui_panel_amoled() ? 0x000000 : 0x10151c; }

/* Audio shares LVGL's core and runs first when both have work. Keep these
 * values together so every task uses the same affinity and priority. */
#define OS_UI_TASK_CORE       0
#define OS_UI_TASK_PRIO       4
#define OS_AUDIO_TASK_CORE    OS_UI_TASK_CORE
#define OS_AUDIO_TASK_PRIO    (OS_UI_TASK_PRIO + 1)

/* Initialize LVGL on the board panel + touch and start the UI task. Call once,
 * after board_init(). */
esp_err_t os_ui_init(void);

/* Guard every lv_* call made outside the LVGL task with this lock. */
/* Hold the display at one angle for as long as a screen needs it, WITHOUT
 * touching the user's stored preference -- os_ui_set_rotation_mode() writes to
 * NVS, which is right for a setting and wrong for an app that wants to be held
 * sideways while it is open. Clearing restores the keyboard's landscape hold
 * if it is on, and the preference otherwise. */
void os_ui_rotation_override(int deg);
void os_ui_rotation_override_clear(void);

void os_ui_lock(void);
void os_ui_unlock(void);

/* The active LVGL display, or NULL before os_ui_init(). */
lv_display_t *os_ui_display(void);

/* Keep a single-line label still when it fits, then scroll longer text in
 * one direction with a pause before the first pass and between repeats. */
void os_ui_label_scroll_circular(lv_obj_t *label);

/* Display rotation: 0, 90, 180 or 270, persisted in NVS. Anything else is
 * taken as 0.
 *
 * THERE IS NO AUTO. It existed, read the accelerometer every 700 ms, and was
 * removed: a device resting on a desk flipped on a nudge, the poll shared I2C
 * port 2 with the camera's SCCB and had to be paused around it, and it held
 * the IMU awake for a decision the user never asked to have made. A screen
 * that turns when you did not ask is worse than one that does not turn. */
void os_ui_set_rotation_mode(int mode);
int  os_ui_rotation_mode(void);

/* --- landscape while the keyboard accessory is attached -------------------
 *
 * A QWERTY the width of the device is a landscape keyboard; holding the screen
 * portrait above it is holding it sideways. So the accessory being plugged in
 * turns the screen 90 degrees, through a hold of its own (under an app's
 * os_ui_rotation_override(), over the setting) rather than through the
 * setting -- unplugging it has to give back whatever the person had chosen,
 * and a preference that silently rewrote itself could not.
 *
 * IT IS A SETTING BECAUSE THE ANSWER IS NOT ALWAYS YES. A keyboard left
 * attached on a desk, a screen being read rather than typed into: both are
 * reasons to want it upright. On by default, because the other way round is a
 * device that ignores the keyboard somebody just plugged in.
 *
 * os_ui_keyboard_landscape_apply() reconciles the two; it is safe to call on a
 * tick and does nothing when nothing has changed. */
void os_ui_set_keyboard_landscape(bool on);
bool os_ui_keyboard_landscape(void);
void os_ui_keyboard_landscape_apply(bool keyboard_attached);

/* The angle the display is ACTUALLY at right now, which is not the same as
 * the mode: auto resolves to an angle, and an override replaces it. Anything
 * that has to undo the screen's rotation -- the camera's 2D transform -- must
 * ask this rather than assume. */
int  os_ui_rotation_applied(void);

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
/* Was the touch that just ended a DRAG rather than a tap?
 *
 * A tap is a press and a release in the same place. Sixteen pixels is under a
 * millimetre and a half on this panel -- more than a finger wobbles holding
 * still, far less than any deliberate drag.
 *
 * For click handlers that sit inside something scrollable. LVGL swallows the
 * click that ends a scroll only when it is sure the scroll was its own, and a
 * child that moves under the finger -- a swipe row, a day cell in a scrolling
 * month -- is enough to make it unsure. Ask this first and do nothing when it
 * says yes. */
#define OS_UI_TAP_SLOP_PX 16
bool os_ui_was_drag(void);

/* MULTI-TOUCH, FOR THE SCREENS THAT ASK FOR IT.
 *
 * Off by default: the full touch report costs several times the bus traffic of
 * the one-finger read every other screen lives on. While it is on, the read
 * callback feeds every finger to LVGL's gesture recognisers, so the pressed
 * object receives LV_EVENT_GESTURE for a pinch (lv_event_get_gesture_type(),
 * lv_event_get_gesture_state() and lv_event_get_pinch_scale()).
 *
 * The pointer every widget sees stays the FIRST finger. If that one lifts while
 * another is still down, the pointer is released and stays released until
 * every finger is up: handing it to the other finger would teleport it, and
 * the jump would read as a drag. Call from the LVGL task; a screen that turns
 * it on turns it off again when it goes. */
void os_ui_set_multitouch(bool on);

/* The fingers down right now, in display coordinates (after rotation), the
 * pointer finger first. Writes at most `max` into `out` (which may be NULL to
 * just count) and returns how many are down. With multi-touch off it returns
 * 0: it reports only what the multi-touch read saw. */
int os_ui_touch_points(lv_point_t *out, int max);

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
