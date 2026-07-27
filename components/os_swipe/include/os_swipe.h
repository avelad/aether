/*
 * os_swipe — a list row that swipes aside to reveal a delete button.
 *
 * Notes and the Recorder each grew their own "swipe left and it is gone"
 * handler, and both had the same problem: the gesture WAS the deletion. One
 * careless flick while scrolling and the note was gone, with nothing to press
 * and nothing to undo. The comment in Notes argued the gesture is "awkward to do
 * by accident", which is not a property anyone should have to rely on.
 *
 * So the swipe now only *offers*: it slides the row aside and shows a trash
 * button. Deleting takes a second, deliberate tap on that button. Swiping back —
 * or tapping the row, or opening another row — puts it away and nothing happens.
 * Two actions, and the destructive one is the one you aim at.
 *
 * Only one row is ever open, so the screen never has two armed deletes on it.
 *
 * Usage: call os_swipe_row_create() where you would have created the row object,
 * and build the row's contents into what it returns.
 */
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Create a swipeable row under `parent`.
 *
 * Returns the FRONT panel — build the row's contents into that, not into
 * `parent`. It is a plain container with no layout of its own, so set whatever
 * flex flow the row needs.
 *
 * `on_delete` is called with `user` as the event user-data when the revealed
 * trash is tapped. It is never called by the swipe itself.
 *
 * `on_click` is optional: it fires when the row is tapped while closed, which is
 * how a row opens its item. Tapping while open closes instead, so a revealed
 * delete cannot be dismissed straight into opening something. */
lv_obj_t *os_swipe_row_create(lv_obj_t *parent, lv_event_cb_t on_delete,
                              lv_event_cb_t on_click, void *user);

/* Close whichever row is open, if any. Call when the list is rebuilt or the
 * screen goes away, so a stale pointer is never animated. */
void os_swipe_close_open(void);

#ifdef __cplusplus
}
#endif
