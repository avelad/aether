/*
 * os_dropdown — one answer out of a list that opens, for a form.
 *
 * For five or more answers, or where a row of chips does not fit. The answers
 * are lines of one text, as in LVGL: ask with lv_dropdown_get_selected() on
 * LV_EVENT_VALUE_CHANGED. It is as wide as its parent and shares the width of a
 * row; os_dropdown_fit() makes it as wide as its longest answer, for the end of
 * a line of settings.
 */
#pragma once

#include <stdint.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* `options` is copied, and may be NULL until os_dropdown_set(). */
lv_obj_t *os_dropdown(
    lv_obj_t *parent, const char *options, uint32_t selected, lv_event_cb_t changed, void *user_data);

/* Other answers, at the width it has or, after os_dropdown_fit(), at theirs. */
void os_dropdown_set(lv_obj_t *dropdown, const char *options, uint32_t selected);

void os_dropdown_fit(lv_obj_t *dropdown);

#ifdef __cplusplus
}
#endif
