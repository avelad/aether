#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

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

/* Embedded artwork belonging to this song, never its folder. NULL/zero length
 * selects a music note. The widget owns its fitted pixels and decodes through
 * image_decode's worker only while a card is mounted. All setters run on the
 * UI task (or under its lock), including progress from a playback UI timer. */
void os_nowplaying_set_artwork(const char *path, uint32_t offset, uint32_t length);
void os_nowplaying_set_progress(uint32_t elapsed, uint32_t duration);

/* Seek in seconds, committed once when the progress slider is released.
 * NULL or an unknown duration leaves the track visible but disabled. The
 * callback queues work with the player; it must not decode/seek on LVGL. */
void os_nowplaying_set_seek(void (*seek)(uint32_t elapsed));

/* Nothing is loaded any more -- Stop, or the app going away. Every bar hides. */
void os_nowplaying_clear(void);

/* What the bar does when it is touched. `open` is the row itself: bring the
 * user to the full now-playing view. `toggle` is the play/pause glyph. Either
 * may be NULL; a missing toggle leaves its target visible and disabled. */
void os_nowplaying_set_controls(void (*open)(void), void (*toggle)(void));

/* Stepping, for a bar that shows transport controls. Registered separately
 * from the two above because not every player has a next: a voice memo does
 * not. Either may be NULL: its button stays visible but dimmed and disabled,
 * keeping the transport positions stable. Publish current availability
 * after queue, position or repeat changes; existing bars update in place. */
void os_nowplaying_set_steps(void (*prev)(void), void (*next)(void));

/* The small icon-only Stop at the top right. NULL disables its action. */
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
 * flex column is a gap nobody asked for.
 * Compact metadata leaves room for the PIN keypad; transport targets retain
 * their 96/112 px sizes. Both orientations use the same stacked card. */
lv_obj_t *os_nowplaying_bar(lv_obj_t *parent, bool compact);

#ifdef __cplusplus
}
#endif
