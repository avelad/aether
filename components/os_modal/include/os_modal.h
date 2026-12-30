/*
 * os_modal — a card over a scrim, on the top layer.
 *
 * It owns what every dialog has to get right: the scrim, which keeps the screen
 * behind from being touched and closes the card with a tap outside; the font,
 * which nothing on the top layer inherits; the card's width and look; and the
 * teardown. It hands back an empty card. For a question before deleting there
 * is os_confirm.h, and for a list of options os_choice.h.
 */
#pragma once

#include <stdbool.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    OS_MODAL_CENTRE,   /* a card in the middle — a question, a confirmation */
    OS_MODAL_SHEET,    /* a card against the bottom — a list of choices */
} os_modal_pos_t;

/* Open a modal and return the CARD to fill. Never NULL.
 *
 * The scrim, the card, the theme font, tap-outside-to-close and the teardown
 * all belong here. Fill the card with rows the way you would fill any
 * container; it is a flex column with the screen margin already applied.
 *
 * Opening while one is already open closes the first: there is one top layer
 * and two cards on it is never what anybody meant. */
lv_obj_t *os_modal_open(os_modal_pos_t pos);

/* Close whatever is open. Safe when nothing is. */
void os_modal_close(void);

/* How much of the shell sits below a SHEET, in pixels: the navigation bar
 * upright, 0 when it is hidden and 0 sideways. The shell calls it whenever the
 * bar changes; an open sheet moves with it. */
void os_modal_set_bottom_inset(int32_t px);

/* Whether one is open. Ask this instead of keeping a pointer: a tap on the
 * scrim closes the card without telling whoever opened it. */
bool os_modal_is_open(void);

#ifdef __cplusplus
}
#endif
