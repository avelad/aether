/*
 * os_slider — a quantity dragged between two ends.
 *
 * The track is 16 px and answers to 88. `changed` gets LV_EVENT_VALUE_CHANGED
 * all along the drag, and LV_EVENT_RELEASED can be listened to on the slider for
 * what is only worth doing at the end; ask it with lv_slider_get_value().
 */
#pragma once

#include <stdint.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* As wide as its parent, less the room its knob needs at both ends. In a
 * row it goes in a column of its own: LVGL shares a row's width out without the
 * margins, and the knob would run past the end. */
lv_obj_t *os_slider(lv_obj_t *parent, int32_t min, int32_t max, int32_t value, uint32_t accent,
    lv_event_cb_t changed, void *user_data);

#ifdef __cplusplus
}
#endif
