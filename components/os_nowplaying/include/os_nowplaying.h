#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * os_nowplaying — one bar, two homes.
 *
 * The Music app already had a "what is playing" strip at the top of its list.
 * The control centre wants the same thing, and a second implementation of it
 * would drift: two colours, two truncation rules, two ideas of what a paused
 * track looks like. So the bar is built once here and the state it draws is
 * published by whoever is playing.
 *
 * WHY THIS IS ITS OWN COMPONENT rather than living in app_music: os_ctrl must
 * not depend on an app. It already depends on os_audio and os_list, and this
 * follows os_list exactly -- a small shared widget both sides may require.
 * The player registers callbacks; the widget calls them; neither end knows the
 * other exists.
 */

/* Published by the player. `artist` may be NULL or empty. Calling this with a
 * different title is how a track change reaches every bar on screen. */
void os_nowplaying_set(const char *title, const char *artist, bool playing);

/* Nothing is loaded any more -- Stop, or the app going away. Every bar hides. */
void os_nowplaying_clear(void);

/* True when there is something to show. */
bool os_nowplaying_active(void);
bool os_nowplaying_playing(void);

/* What the bar does when it is touched. `open` is the row itself: bring the
 * user to the full now-playing view. `toggle` is the play/pause glyph. Either
 * may be NULL, and the widget then simply does not offer that action -- which
 * is the honest behaviour for a player that has gone away. */
void os_nowplaying_set_controls(void (*open)(void), void (*toggle)(void));

/* Build the bar into `parent`, or return NULL when nothing is playing.
 *
 * Returning NULL rather than an empty row is deliberate: the caller decides
 * what an absent bar means for its layout, and a zero-height placeholder in a
 * flex column is a gap nobody asked for. */
lv_obj_t *os_nowplaying_bar(lv_obj_t *parent);

#ifdef __cplusplus
}
#endif
