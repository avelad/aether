/*
 * os_empty — the state of a list with nothing in it: what is missing, and why.
 *
 * The second line is the reason this is a component (UI-DESIGN §13). A radio
 * that has not heard anything yet looks exactly like a radio that is off, so
 * `hint` is a parameter: passing NULL is right for Notes, whose empty list
 * needs no explanation, but somebody has to decide it.
 */
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Fill `parent` with an empty state. Returns the container, so a caller that
 * shows and hides it can keep the handle.
 *
 * `title` is required: "Nothing yet", "No notes yet".
 * `hint` may be NULL, and should not be when the emptiness has a cause the
 * person cannot see from the screen.
 *
 * Both are already localised — this component owns no strings. */
lv_obj_t *os_empty(lv_obj_t *parent, const char *title, const char *hint);

#ifdef __cplusplus
}
#endif
