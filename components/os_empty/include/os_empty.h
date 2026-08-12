/*
 * os_empty — the screen that says there is nothing here, and why.
 *
 * Thirteen apps have an empty state. They were drawn three different ways in
 * two different greys with three different top paddings: Notes `8a949e` at
 * 40 px, the Recorder `7d8590` at 16, Remote ID a two-label container at 24.
 * None of that was a decision.
 *
 * BUT THE REASON TO BUILD IT IS THE SECOND LINE, NOT THE FIRST — UI-DESIGN §13.
 *
 * Only two apps in this OS explain WHY a list is empty:
 *
 *     "Battery-powered sensors advertise every few seconds. Give it time."
 *
 * Every other one says "No notes yet" and stops. And the difference matters
 * most exactly where the list is empty for a reason the person cannot see: a
 * radio that has not heard anything yet looks identical to a radio that is off.
 *
 * So `hint` is a parameter rather than something an author may or may not
 * remember to add. Passing NULL is allowed and correct for Notes — an empty
 * notebook needs no explanation — but it is now a decision somebody made,
 * which is the part a style guide cannot do for you.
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
