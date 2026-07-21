/*
 * os_input — the shared virtual keyboard, so no app builds its own. Bind a text
 * area with os_input_bind() and the OS shows/hides one shared keyboard on focus.
 *
 * TODO(phase1): physical keyboard (TCA8418 accessory) feeds the same focused
 * field, and the screen forces landscape while a keyboard is up (needs rotation).
 */
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Create the shared (hidden) keyboard on the top layer. Call once from the shell. */
void os_input_init(void);

/* Auto show/hide the shared keyboard when `textarea` gains/loses focus. */
void os_input_bind(lv_obj_t *textarea);

/* Like os_input_bind(), but the keyboard opens as a numeric keypad (0-9, ⌫, OK)
 * — for PIN and number fields. */
void os_input_bind_number(lv_obj_t *textarea);

#ifdef __cplusplus
}
#endif
