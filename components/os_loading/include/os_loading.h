/*
 * os_loading — the ring that says something is on its way.
 *
 * It turns when nobody knows how much is left, and fills with the percentage in
 * its middle when somebody does. A percentage is only ever a measured one:
 * pass OS_LOADING_UNKNOWN rather than a guess.
 *
 * A turning ring is invisible for its first 300 ms, so a wait too short to read
 * does not flash. Rebuilding a screen that already shows one carries on where
 * it was.
 *
 * LVGL task only. The ring owns its animation, which ends with the object.
 */
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OS_LOADING_UNKNOWN (-1)

typedef enum {
    OS_LOADING_SMALL,    /* 28 px, beside a word: no figure inside */
    OS_LOADING_MEDIUM,   /* 88 px, beside its two lines */
    OS_LOADING_LARGE,    /* 128 px, alone on the screen */
} os_loading_size_t;

/* The ring alone, turning. `color` is the app's own. */
lv_obj_t *os_loading(lv_obj_t *parent, os_loading_size_t size, uint32_t color);
/* 0 to 100, or OS_LOADING_UNKNOWN. */
void os_loading_set(lv_obj_t *ring, int pct);

/* In place of a list: a large ring over `title` and `line`. */
lv_obj_t *os_loading_page(lv_obj_t *parent, const char *title, const char *line, uint32_t color);
/* In a card or among other things: a medium ring with `title` and `line` at its
 * side. The line of a download is os_fmt_transfer()'s. */
lv_obj_t *os_loading_row(lv_obj_t *parent, const char *title, const char *line, uint32_t color);
/* Either of the two, as it goes. NULL leaves a text as it is; an empty line
 * takes no room. */
void os_loading_update(lv_obj_t *box, int pct, const char *title, const char *line);

#ifdef __cplusplus
}
#endif
