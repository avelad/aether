/*
 * os_list — a vertically scrolling list that renders in pages.
 *
 * LVGL has no virtual list: every row is a real object tree, so a folder with
 * a few hundred entries would build (and keep alive) thousands of objects.
 * This keeps only a page of rows alive and appends a "Show more (n/total)"
 * row while more remain, so the live object count stays bounded whatever the
 * data size. Any app can use it — it knows nothing about the rows themselves.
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

#ifdef __cplusplus
}
#endif
