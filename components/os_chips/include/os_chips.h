/*
 * os_chips — small choices, and the two buttons that narrow and order a list.
 *
 * A chip is a secondary choice drawn 64 px tall and tapped at 88 (os_metrics.h).
 * On, it wears the app's accent.
 *
 * FILTER AND SORT are the same two chips over every list, in that order. A chip
 * says "Filter" or "Sort" while the list is as it comes, and names the choice,
 * lit, once it is not: a list that hides rows says so without being asked. Each
 * opens a sheet of chips with os_choice_open() (docs/components/filter-sort.md).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A row for chips, the width of its parent. It wraps, and its gaps let the hit
 * areas meet without overlapping. */
lv_obj_t *os_chips(lv_obj_t *parent);

lv_obj_t *os_chip(
    lv_obj_t *parent, const char *text, bool on, uint32_t accent, lv_event_cb_t clicked, void *user_data);

/* Lights or dims a chip, in the accent it was made with. */
void os_chip_set(lv_obj_t *chip, bool on);
void os_chip_set_text(lv_obj_t *chip, const char *text);

/* A symbol of aether_icons_28 before the text. */
void os_chip_icon(lv_obj_t *chip, const char *symbol);

/* An answer that is not possible now: dimmed, and it takes no touch. */
void os_chip_disable(lv_obj_t *chip);

/* For a row that has to hold more than fits: smaller text, less margin. */
void os_chip_tight(lv_obj_t *chip);

/* The two over a list. `chosen` is what is chosen, or NULL for the usual. */
lv_obj_t *os_chip_filter(
    lv_obj_t *parent, const char *chosen, uint32_t accent, lv_event_cb_t clicked, void *user_data);
lv_obj_t *os_chip_sort(
    lv_obj_t *parent, const char *chosen, uint32_t accent, lv_event_cb_t clicked, void *user_data);
void os_chip_filter_set(lv_obj_t *chip, const char *chosen);
void os_chip_sort_set(lv_obj_t *chip, const char *chosen);

/* "Clear filters", under the empty state of a list the filter emptied. */
lv_obj_t *os_chip_filter_clear(lv_obj_t *parent, uint32_t accent, lv_event_cb_t clicked, void *user_data);

/* "Try again", under what could not be read. */
lv_obj_t *os_chip_retry(lv_obj_t *parent, uint32_t accent, lv_event_cb_t clicked, void *user_data);

typedef enum {
    OS_CHOICE_FILTER,
    OS_CHOICE_SORT
} os_choice_kind_t;

/* One question of a sheet. Exactly one of its answers is chosen, unless
 * `several`: then each is on or off by itself. */
typedef struct {
    const char *heading;      /* NULL when the sheet has only this one */
    const char *const *names; /* `count` answers, in the system's language */
    const int *counts;        /* how many rows each leaves, or NULL */
    int count;
    int chosen; /* the index; with `several`, a bit for each */
    bool several;
} os_choice_group_t;

/* Answer `index` of group `group` was tapped. */
typedef void (*os_choice_cb_t)(int group, int index, void *user_data);

#define OS_CHOICE_GROUPS 4

/* The sheet behind the two chips. A single question with a single answer closes
 * it; otherwise it stays for more, until the close button or a tap outside. The
 * texts are copied. `note` is a line under the chips, or NULL. */
void os_choice_open(os_choice_kind_t kind, const os_choice_group_t *groups, int count, uint32_t accent,
    const char *note, os_choice_cb_t cb, void *user_data);

#ifdef __cplusplus
}
#endif
