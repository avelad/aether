/* os_copy — a text goes to the clipboard, and the screen says so.
 *
 * os_clipboard.h only keeps the text. Every copy a person asks for goes through
 * here, so that none of them is silent (docs/components/copy.md). */
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Copies it, with a short "Copied" at the bottom of the screen. An empty text
 * does nothing. */
void os_copy(const char *text);

/* Holding the label copies what it says at that moment. For a value somebody
 * may want elsewhere: an identifier, an address, coordinates. os_pair() has it
 * already. The label starts taking the touches that land on it, so not for one
 * inside a row that opens something. */
void os_copy_on_hold(lv_obj_t *label);

#ifdef __cplusplus
}
#endif
