/*
 * os_ui_touch — several fingers in, one pointer and LVGL's gestures out.
 *
 * Shared by the board's read callback (os_ui.c) and the simulator's
 * (sim/os_ui_sim.c), so the two cannot disagree about which finger is the
 * pointer or when a pinch ends. See os_ui_set_multitouch() in os_ui.h.
 */
#include "os_ui.h"
#include "os_ui_touch.h"
#include "lvgl_private.h"   /* lv_indev_t's recognizers[] */

/* LVGL's recognisers track two contacts (LV_GESTURE_MAX_POINTS) and skip any
 * more, so there is nothing to gain from feeding a third. */
#define FINGERS 2

static bool s_on;
static uint8_t s_id[FINGERS];
static lv_point_t s_pt[FINGERS];        /* display coordinates */
static int s_n;
static uint8_t s_pointer;            /* 0: no pointer finger yet */
static bool s_pointer_lost;

void os_ui_set_multitouch(bool on)
{
    s_on = on;
}
bool os_ui_touch_multitouch(void)
{
    return s_on;
}

int os_ui_touch_points(lv_point_t *out, int max)
{
    if (out) {
        for (int i = 0; i < s_n && i < max; i++) {
            out[i] = s_pt[i];
        }
    }
    return s_n;
}

#if LV_USE_GESTURE_RECOGNITION

/* PINCH ONLY.
 *
 * LVGL runs its two-finger recognisers side by side and the first to cross
 * its threshold wins, resetting the others. Rotation needs ~11 degrees
 * (LV_INDEV_DEF_GESTURE_ROTATION_THRESHOLD) and the two-finger swipe 50 px of
 * the midpoint (the indev's gesture limit), and a real pinch turns and drifts
 * that much long before the fingers are 150 % apart: measured on the V1's
 * HI8561, every pinch came out as ROTATE within ~120 ms and Maps never saw a
 * pinch. Nothing here uses either, so they are not run at all. There is no
 * public switch for that; a recogniser without a function is skipped. */
void os_ui_touch_init(lv_indev_t *indev)
{
    indev->recognizers[LV_INDEV_GESTURE_ROTATE].recog_fn = NULL;
    indev->recognizers[LV_INDEV_GESTURE_TWO_FINGERS_SWIPE].recog_fn = NULL;
}

bool os_ui_touch_feed(
    lv_indev_t *indev, lv_indev_data_t *data, const board_touch_point_t *pts, int n, int *x, int *y)
{
    if (n > FINGERS) {
        n = FINGERS;
    }

    /* LVGL's recognisers want events, not frames: a RELEASED for every finger
     * that went, then the ones still down. */
    lv_indev_touch_data_t ev[2 * FINGERS];
    int ne = 0;
    const uint32_t now = lv_tick_get();
    for (int i = 0; i < s_n; i++) {
        bool still = false;
        for (int j = 0; j < n; j++) {
            if (pts[j].id == s_id[i]) {
                still = true;
            }
        }
        if (still) {
            continue;
        }
        ev[ne].point = s_pt[i];
        ev[ne].state = LV_INDEV_STATE_RELEASED;
        ev[ne].id = s_id[i];
        ev[ne].timestamp = now;
        ne++;
    }

    /* The recognisers see the same coordinates the widgets do: LVGL rotates
     * only data->point, so the fingers get the identical treatment here. */
    lv_display_t *disp = lv_indev_get_display(indev);
    const bool ccw = lv_indev_get_ccw(indev);
    for (int j = 0; j < n; j++) {
        lv_point_t p = {pts[j].x, pts[j].y};
        if (disp) {
            if (ccw) {
                lv_display_rotate_point_ccw(disp, &p);
            } else {
                lv_display_rotate_point(disp, &p);
            }
        }
        s_id[j] = pts[j].id;
        s_pt[j] = p;
        ev[ne].point = p;
        ev[ne].state = LV_INDEV_STATE_PRESSED;
        ev[ne].id = pts[j].id;
        ev[ne].timestamp = now;
        ne++;
    }
    s_n = n;

    /* Called on every read, empty or not: a gesture ends on the read after
     * its finger lifts, and only an update moves it on. */
    lv_indev_gesture_recognizers_update(indev, ev, (uint16_t)ne);
    lv_indev_gesture_recognizers_set_data(indev, data);

    /* The pointer is the first finger down, for as long as it stays down. */
    if (n == 0) {
        s_pointer = 0;
        s_pointer_lost = false;
        return false;
    }
    if (s_pointer_lost) {
        return false;
    }
    if (s_pointer == 0) {
        s_pointer = pts[0].id;
    }
    for (int j = 0; j < n; j++) {
        if (pts[j].id != s_pointer) {
            continue;
        }
        *x = pts[j].x;
        *y = pts[j].y;
        return true;
    }
    s_pointer_lost = true;           /* it lifted with another finger still down */
    return false;
}

#else

void os_ui_touch_init(lv_indev_t *indev)
{
    (void)indev;
}

bool os_ui_touch_feed(
    lv_indev_t *indev, lv_indev_data_t *data, const board_touch_point_t *pts, int n, int *x, int *y)
{
    (void)indev;
    (void)data;
    s_n = 0;
    if (n <= 0) {
        return false;
    }
    *x = pts[0].x;
    *y = pts[0].y;
    return true;
}

#endif
