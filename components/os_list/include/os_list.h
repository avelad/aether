/*
 * os_list — a vertically scrolling list with paging or an opt-in virtual window.
 *
 * LVGL has no virtual list: every row is a real object tree, so a folder with
 * a few hundred entries would build (and keep alive) thousands of objects.
 * The default appends a "Show more (n/total)" row after each page. Its object
 * count grows as pages are opened. Fixed-height lists can opt in to a bounded
 * window with os_list_set_virtual().
 */
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Build one row for `index` under `parent`. Called only for visible pages. */
typedef void (*os_list_row_cb)(lv_obj_t *parent, int index, void *user);

/* Create the list. It grows to fill its parent and scrolls vertically. */
lv_obj_t *os_list_create(lv_obj_t *parent);

/* Point the list at `total` items and render from the first page. */
void os_list_set(lv_obj_t *list, int total, os_list_row_cb row, void *user);

/* Update live data without collapsing expanded pages or moving the viewport. */
void os_list_update(lv_obj_t *list, int total, os_list_row_cb row, void *user);

/* Re-render the same source, keeping how many pages are open (use after the
 * underlying data changed, e.g. an item was deleted). */
void os_list_refresh(lv_obj_t *list);

/* Rows shown per page (first page and each "Show more"). Default 60. */
void os_list_set_page_size(lv_obj_t *list, int rows);

/* Opt in to a bounded, continuously scrolling window. Every row callback must
 * create exactly one direct child of the list, with the given fixed height.
 * Call before os_list_set(). There is no "Show more" button in this mode.
 * Existing paged lists keep their current behaviour. */
void os_list_set_virtual(lv_obj_t *list, int row_height);

/* Call at the start of a row's CLICKED handler. A drag or a tap that stopped
 * moving content must not activate the row. Works in paged and virtual mode. */
bool os_list_click_blocked(lv_obj_t *list, lv_event_t *event);

#ifdef __cplusplus
}
#endif
