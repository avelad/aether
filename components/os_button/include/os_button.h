/*
 * os_button — the buttons with words, and the round ones with a symbol.
 *
 * MAIN is what the screen is for, in the app's accent, and a screen has one.
 * NORMAL is everything else. QUIET has no fill: "not now", beside a main one.
 * DANGER deletes something. All four are 96 px tall or more, because a long
 * translation takes a second line instead of being cut (docs/design/touch.md).
 *
 * A button is as wide as its parent. In a parent that lays its children in a row
 * they share the width; os_buttons() is that row. os_button_fit() makes one as
 * wide as its words, for the end of a list row.
 *
 * Everything inside takes the button's text colour, and the disabled look comes
 * with LV_STATE_DISABLED.
 */
#pragma once

#include <stdint.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

lv_obj_t *os_button(lv_obj_t *parent, const char *text, lv_event_cb_t clicked, void *user_data);
/* `accent` may also be OS_C_BTN, for one that is the main one only at times. */
lv_obj_t *os_button_main(
    lv_obj_t *parent, const char *text, uint32_t accent, lv_event_cb_t clicked, void *user_data);
lv_obj_t *os_button_quiet(lv_obj_t *parent, const char *text, lv_event_cb_t clicked, void *user_data);
lv_obj_t *os_button_danger(lv_obj_t *parent, const char *text, lv_event_cb_t clicked, void *user_data);

/* The row two or three buttons share. */
lv_obj_t *os_buttons(lv_obj_t *parent);

void os_button_set_text(lv_obj_t *button, const char *text);

/* A symbol of aether_icons_28 before the words. */
void os_button_set_icon(lv_obj_t *button, const char *symbol);

/* The fill of a button that changes with what it would do: an accent makes it
 * the main one, OS_C_BTN a normal one. */
void os_button_set_fill(lv_obj_t *button, uint32_t fill);

void os_button_fit(lv_obj_t *button);

/* The two sets of symbols share code points, so a button has to be told. */
typedef enum {
    OS_FACE_LVGL,   /* LV_SYMBOL_x, or a letter */
    OS_FACE_AETHER, /* AETHER_SYM_x */
} os_face_t;

/* Round, with a symbol: 96 px, and 64 px that is tapped at 88 for a header or a
 * crowded row. `fill` is OS_C_BTN, or the accent when it is the screen's main
 * action. os_button_set_text() changes the symbol. */
lv_obj_t *os_button_icon(lv_obj_t *parent, os_face_t face, const char *symbol, uint32_t fill,
    lv_event_cb_t clicked, void *user_data);
lv_obj_t *os_button_icon_small(lv_obj_t *parent, os_face_t face, const char *symbol, uint32_t fill,
    lv_event_cb_t clicked, void *user_data);

/* A list row, a tile, a key: tapped like a button and filled by the caller. */
lv_obj_t *os_button_bare(
    lv_obj_t *parent, uint32_t fill, int32_t radius, lv_event_cb_t clicked, void *user_data);

#ifdef __cplusplus
}
#endif
