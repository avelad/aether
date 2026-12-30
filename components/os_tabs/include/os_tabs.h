/*
 * os_tabs — the sections of one screen, one of them in view.
 *
 * Underlined words over a line, so that they never read as the chips below
 * them, which narrow or order what a section shows (os_chips.h). The one in
 * view is white over the app's accent; the others are dim. They share the width
 * and stand as tall as a finger needs (docs/components/tabs.md).
 *
 * The words are drawn at 26 px, at 20 px where they do not fit, and the row
 * scrolls sideways where not even that is enough.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The bar, the width of its parent. Where it shares a row, give it another
 * width, or lv_obj_set_flex_grow(). */
lv_obj_t *os_tabs(lv_obj_t *parent, uint32_t accent);

lv_obj_t *os_tab(lv_obj_t *tabs, const char *text, bool on, lv_event_cb_t clicked, void *user_data);

/* Puts tab `index`, in the order they were made, in view. */
void os_tabs_set(lv_obj_t *tabs, int index);

/* How many are waiting behind a tab, beside its name. 0 shows nothing. */
void os_tab_count(lv_obj_t *tab, int count);

#ifdef __cplusplus
}
#endif
