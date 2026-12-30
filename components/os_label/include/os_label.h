/* os_label — a text on the screen, and what a one-line label does with a text
 * wider than itself.
 *
 * Call one of the last two once the label has its width; no app sets the long mode
 * that cuts or moves a text by hand (docs/components/label.md). */
#pragma once

#include <stdint.h>
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A text, as wide as it needs. */
lv_obj_t *os_label(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t colour);

/* A text as wide as its parent, on as many lines as it needs. */
lv_obj_t *os_label_wrap(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t colour);

/* For a NAME: a person, a network, a file, a song, a device. It stays still
 * when it fits; a longer one moves sideways, with a pause before each pass, so
 * the whole of it can be read. */
void os_label_scroll(lv_obj_t *label);

/* For what is only a glimpse of something, or is read whole elsewhere: a
 * message's preview, a line of details, a button's caption. It ends in "…".
 * A label with a fixed height is cut at that height, one or more lines. */
void os_label_cut(lv_obj_t *label);

#ifdef __cplusplus
}
#endif
