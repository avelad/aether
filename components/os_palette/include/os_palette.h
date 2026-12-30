/*
 * os_palette — the colours every app shares (docs/design/colour.md).
 *
 * An app has one colour of its own, its accent. Everything else on its screens
 * comes from here, by what it means and not by how it looks: a card, a line of
 * secondary text, a warning. Drawings (maps, charts, the sky) keep the colours
 * the drawing needs.
 */
#pragma once

#include <stdint.h>

#define OS_C_BG    0x000000 /* the ground of a screen */
#define OS_C_WELL  0x0d1117 /* a hollow in a card: a field, a plot, a code block */
#define OS_C_CARD  0x161b22 /* a card, a list row */
#define OS_C_SHEET 0x1c2128 /* what lies over the screen: a sheet, a dialog, a banner */
#define OS_C_BTN   0x26303b /* a button or a chip that is not on, a bar's track */
#define OS_C_LINE  0x30363d /* a border, a hairline */
#define OS_C_OFF   0x3a4654 /* an unlit part: a signal bar, a dot, a switch */

#define OS_C_TEXT  0xe6edf3 /* what is read first */
#define OS_C_DIM   0x9da7b3 /* secondary text, a weak signal */
#define OS_C_FAINT 0x6e7681 /* a control that is disabled, a placeholder */
#define OS_C_WHITE 0xffffff /* text on a dark fill */
#define OS_C_DARK  0x04141c /* text on a light fill */

#define OS_C_BLUE 0x1f6feb /* the system's accent, for an app without its own */
#define OS_C_LINK 0x58a6ff /* text that is tapped, on the ground or on a card */
#define OS_C_GOOD 0x31d35a /* works, connected, strong */
#define OS_C_WARN 0xffb020 /* needs attention, a fair signal */
#define OS_C_BAD  0xff7b72 /* failed, or deletes something */

/* The same meanings as the fill of a button with white text... */
#define OS_C_GOOD_FILL 0x238636
#define OS_C_BAD_FILL  0xda3633
/* ...and as the ground of a notice or of a chosen row. */
#define OS_C_GOOD_DIM 0x123a22
#define OS_C_WARN_DIM 0x2b2412
#define OS_C_BAD_DIM  0x3d1518
#define OS_C_BLUE_DIM 0x1f3b63

/* The text colour that reads on `fill`. */
static inline uint32_t os_palette_on(uint32_t fill)
{
    const uint32_t luma =
        (((fill >> 16) & 0xff) * 299 + ((fill >> 8) & 0xff) * 587 + (fill & 0xff) * 114) / 1000;
    return luma > 140 ? OS_C_DARK : OS_C_WHITE;
}
