/*
 * os_clipboard — one plain-text clipboard for the whole OS.
 *
 * LVGL has none, and neither did this system. It lives at OS level rather than
 * inside Notes so the next app that wants copy/paste inherits it, and so text
 * can eventually move between apps.
 *
 * Content is not persisted: it belongs to this power cycle.
 */
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Longer than any single paste anyone will do on this keyboard, short enough
 * to sit in a static buffer without thinking about it. */
#define OS_CLIPBOARD_MAX 1024

void        os_clipboard_set(const char *text);
const char *os_clipboard_get(void);   /* "" when empty, never NULL */
bool        os_clipboard_has(void);
void        os_clipboard_clear(void);

#ifdef __cplusplus
}
#endif
