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

/* --- getting out of the keyboard's way -------------------------------------
 *
 * The keyboard lives on the top layer, aligned to the bottom of the screen, and
 * nothing underneath is told it arrived. For most screens that is fine: they
 * are lists, and LVGL scrolls the focused field into view. It is NOT fine for a
 * conversation, where the field somebody is typing into has a Send button
 * beside it and both sit at the bottom — exactly where the keyboard lands.
 *
 * A screen that needs to move registers here and is told the height to clear.
 * Zero means the keyboard has gone down. */
int32_t os_input_kb_height(void);
void    os_input_set_kb_cb(void (*fn)(int32_t height));

void os_input_bind_number(lv_obj_t *textarea);

#ifdef __cplusplus
}
#endif
