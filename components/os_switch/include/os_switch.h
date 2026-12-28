/*
 * os_switch — on or off, taking effect at once.
 *
 * One size, 88 x 48, in the app's accent. `changed` gets LV_EVENT_VALUE_CHANGED
 * from the switch, whether the switch or its row was tapped; ask the switch with
 * lv_obj_has_state(sw, LV_STATE_CHECKED), and set it with lv_obj_set_state().
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The usual one: a text, a dimmer line under it or NULL, and the switch. The
 * whole row is tapped. Returns the switch; the row is its parent. */
lv_obj_t *os_switch_row(lv_obj_t *parent, const char *text, const char *note, bool on, uint32_t accent,
    lv_event_cb_t changed, void *user_data);

/* The switch at the end of a row that already holds something else (an icon, a
 * status). The whole row is tapped too. */
lv_obj_t *os_switch_in(lv_obj_t *row, bool on, uint32_t accent, lv_event_cb_t changed, void *user_data);

/* The switch alone, for a row that opens something of its own when tapped. */
lv_obj_t *os_switch(lv_obj_t *parent, bool on, uint32_t accent, lv_event_cb_t changed, void *user_data);

#ifdef __cplusplus
}
#endif
