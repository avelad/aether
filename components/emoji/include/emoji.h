/*
 * Colour emoji as LVGL fonts.
 *
 * Two faces, both backed by the same generated image set (see
 * components/assets/aether_emoji.c and tools/gen-emoji.py):
 *
 *   emoji_font_text()  18 px, meant to be aether_font_16's .fallback, which is
 *                      what gives every label in the OS emoji at once.
 *   emoji_font_key()   28 px, the keyboard picker's own font. Falls back to
 *                      aether_font_16 so its "abc" and backspace keys draw.
 *
 * Both are created on first use and never freed — they live as long as the UI.
 * A codepoint outside the generated set resolves to nothing and LVGL draws its
 * placeholder box; the set itself is listed in aether_emoji.h.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

lv_font_t *emoji_font_text(void);
lv_font_t *emoji_font_key(void);

/* The picture for a codepoint at the label size (18 px) or the picker size
 * (28 px), or NULL when the set does not carry it. For a caller that draws the
 * glyph itself -- a map pin -- and for anything that must know whether a glyph
 * WILL draw before offering it, because a codepoint outside the set is a box. */
const lv_image_dsc_t *emoji_image(uint32_t codepoint, bool big);

#ifdef __cplusplus
}
#endif
