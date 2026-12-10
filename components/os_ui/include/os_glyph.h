/*
 * os_glyph — an app's mark wherever the shell shows it.
 *
 * A built-in app's mark is a symbol in the icon font; an app from the card
 * brings its own as an image (a white glyph on transparency). A glyph is
 * always a label, so the callers keep styling it as text: given an image, the
 * label is emptied, sized to its font's line height and shows the image in it,
 * scaled to that height and tinted to the label's colour.
 */
#pragma once

#include <stdint.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A new glyph in `font` and `color`: `img` when it is not NULL, else `sym`. */
lv_obj_t *os_glyph_create(lv_obj_t *parent, const char *sym, const void *img, const lv_font_t *font,
    uint32_t color);

/* Changes what it shows; does nothing when it already shows that. */
void os_glyph_set(lv_obj_t *glyph, const char *sym, const void *img);

/* Text colour and image tint together. */
void os_glyph_set_color(lv_obj_t *glyph, uint32_t color);

#ifdef __cplusplus
}
#endif
