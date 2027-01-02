/* os_box — the containers a screen is laid out with.
 *
 * An lv_obj comes with the theme's fill, border, corners and gaps, scrolls,
 * and keeps every tap that lands on it from the row it is in. These start with
 * none of that: what one has is what its name says (docs/components/layout.md).
 * One that has to answer a tap, a swipe or a drag says so with
 * lv_obj_set_clickable(): LVGL scrolls only what a finger can hit. */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Nothing but a place for other objects. The caller gives it its size. */
lv_obj_t *os_box(lv_obj_t *parent);

/* The same with a colour under it. A whole screen takes os_box(): its ground is
 * the shell's, and differs with the panel. */
lv_obj_t *os_box_fill(lv_obj_t *parent, uint32_t colour, int32_t radius);

/* As wide as its parent and as tall as its contents, `gap` between them. */
lv_obj_t *os_flex(lv_obj_t *parent, lv_flex_flow_t flow, int32_t gap);
lv_obj_t *os_column(lv_obj_t *parent, int32_t gap);
/* Its contents start at the left and are centred on one line. */
lv_obj_t *os_row(lv_obj_t *parent, int32_t gap);

/* As wide as its parent, or in a parent that lays its children in a row, an equal
 * share of what is left in it. */
void os_fill_width(lv_obj_t *o);

/* A column on OS_C_CARD, with its margins. */
lv_obj_t *os_card(lv_obj_t *parent);

/* A card whose rows reach its edges, each with its own margins: what a row shows
 * while it is pressed keeps to the card's corners. */
lv_obj_t *os_card_rows(lv_obj_t *parent);

/* The colour and the corners of a card, for an object that is something else
 * already: a list, a panel over a map. */
void os_card_ground(lv_obj_t *o);

/* A column that takes the height left in its parent and scrolls. */
lv_obj_t *os_scroller(lv_obj_t *parent, int32_t gap);

/* Brings a row into view, a third of the way down: the one that was opened, when
 * its screen gives way to the list again. */
void os_scroll_to(lv_obj_t *row);

/* Whether the screen is held sideways. The keyboard opening does not change it. */
bool os_wide(void);

/* A line of a card: what it is, dim, and its value at the right, which wraps
 * when it is long and is copied by holding it (os_copy.h). Returns the value's label, for a screen that updates it. */
lv_obj_t *os_pair(lv_obj_t *parent, const char *name, const char *value, uint32_t colour);

#ifdef __cplusplus
}
#endif
