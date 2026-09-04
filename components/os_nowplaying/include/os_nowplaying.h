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

/* Stepping, for a bar that shows transport controls. Registered separately
 * from the two above because not every player has a next: a voice memo does
 * not, and a bar drawn for one should not offer buttons that do nothing.
 * Either may be NULL and that button is then simply not built. */
void os_nowplaying_set_steps(void (*prev)(void), void (*next)(void));

/* Stopping, which is what swiping the bar aside offers.
 *
 * When this is registered the bar becomes an os_swipe row: the gesture only
 * REVEALS a trash, and stopping takes a second deliberate tap on it. That is
 * the OS's one idiom for "swipe to remove", and it is the right one here --
 * a careless flick while scrolling a list should not silence the music.
 *
 * NULL leaves the bar as a plain row that does not swipe. */
void os_nowplaying_set_stop(void (*stop)(void));

/* Press it from somewhere that is not the bar. The alarm clock is the caller:
 * it is about to take the audio codec, and a player left streaming into a
 * channel that has been retuned under it does not stop — it runs to the end of
 * the file in silence and starts the next track. Safe when nothing is playing
 * and when no player has registered. */
void os_nowplaying_stop(void);



/* Build the bar into `parent`, or return NULL when nothing is playing.
 *
 * Returning NULL rather than an empty row is deliberate: the caller decides
 * what an absent bar means for its layout, and a zero-height placeholder in a
 * flex column is a gap nobody asked for. */
lv_obj_t *os_nowplaying_bar(lv_obj_t *parent);

/* THERE IS ONE BAR AND IT IS THE SAME EVERYWHERE. There used to be two -- a
 * compact one for lists and a full one for the lock screen -- and the result
 * was three screens showing the same player with different controls on it.
 * Which buttons you get should not depend on which way you reached the music.
 * The full set is the one that survives: previous and next are the reason to
 * have a bar somewhere other than the app. */

#ifdef __cplusplus
}
#endif
