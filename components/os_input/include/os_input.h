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
/* Bind a multi-line field (a note body). Same keyboard, except the bottom-right
 * key becomes a newline instead of "done" — dismissing is then the app's job,
 * since a note has no other way to type a line break. Never use this for a PIN
 * or a name field, where a newline is nonsense. */
void os_input_bind_multiline(lv_obj_t *textarea);

/* Put the keyboard away. Single-line fields do this from their own "done" key;
 * a multiline field has no such key, so its app must offer the control. */
void os_input_hide(void);

void os_input_bind_number(lv_obj_t *textarea);

#ifdef __cplusplus
}
#endif
