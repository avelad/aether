/*
 * os_metrics — the numbers from UI-DESIGN §2, in one place, with no dependencies.
 *
 * WHY THIS EXISTS. The touch floor lived in three forms and none of them could
 * see the others: prose in UI-DESIGN §2, a `TOUCH_FLOOR` in the simulator's
 * checker, and nothing at all in the apps — where every list row was
 * `LV_SIZE_CONTENT`, so its height was whatever the text happened to need. A
 * rule the code cannot reference is a rule the code cannot follow.
 *
 * It is header-only and requires only LVGL, which every file that draws
 * anything already has. The first attempt put
 * these in os_core.h, which would have made a swipe row — a leaf widget —
 * depend on the shell, the GNSS service and the board. A number about fingers
 * should not drag the operating system in behind it.
 *
 * A FINGERTIP IS 8 TO 10 MM AND DOES NOT SHRINK BECAUSE THE SCREEN DID. Both
 * major systems put the minimum in the same place — Material 48 dp = 7.62 mm,
 * Apple 44 pt = 7.0 mm — and this panel is 2x, so 1 dp is 2 px.
 */
#pragma once

#include <stdint.h>
#include "lvgl.h"

/* Nothing tappable may be smaller. 7.0 mm. `--audit-touch` fails on it. */
#define OS_TOUCH_FLOOR   88

/* The standard: list rows, buttons, bar controls. 7.7 mm.
 *
 * USE IT AS A HEIGHT, NOT AS `min_height`, ON A ROW-FLOW CONTAINER.
 *
 * This was learned the hard way and it is the whole reason this comment is
 * long. `lv_obj_set_style_min_height()` on an `LV_SIZE_CONTENT` object grows
 * the BOX and does not move the children: LVGL places a flex row's items in
 * the track it computed from their content, and applies the clamp afterwards.
 * The result is a 96 px row with its icon and text pinned to the top and 50 px
 * of nothing underneath — which is exactly what Files looked like, and it was
 * reported by a person, not by a check.
 *
 * A COLUMN-flow row does not show it, because there the vertical is the MAIN
 * axis and main placement uses the final size. That is why Notes and Meshtastic
 * came out right and every row-flow list came out wrong; the inconsistency was
 * invisible in code review and obvious in a screenshot.
 *
 * `lv_obj_update_layout()` after adding the children does NOT fix it. An
 * invisible spacer child of this height does, but it adds its own padding to
 * the track and makes the row taller than the floor.
 *
 * So: `lv_obj_set_height(row, OS_ROW_MIN)`. The cost is that content taller
 * than 96 px would clip — nothing in this OS has any (the tallest natural row
 * is Notes at 72), and a row that genuinely needs more should set its own
 * height and say why. */
#define OS_ROW_MIN       96

/* Primary actions, and anything used while walking. 9.0 mm. */
#define OS_TOUCH_COMFY  112

/* Two controls closer than this merge under a thumb. 1.3 mm. */
#define OS_TOUCH_GAP     16

/* A CHIP: a tab, a band filter, a preset. 64 px drawn, 5.1 mm.
 *
 * This is not an exemption from the floor, it is the OTHER half of §2 — "the
 * visual size and the touch size are different numbers" — and the first attempt
 * got it wrong in a way worth writing down. Every chip and tab in the OS was
 * grown to 96 px DRAWN, and the result was reported back as "horrible y
 * enormes": three band filters the size of buttons on a landing page, month
 * arrows bigger than the dates they scroll.
 *
 * A chip is a secondary control. Android draws them at 32 dp and iOS at 32 pt —
 * 64 px here — and both reach the floor with an invisible margin instead. So:
 * draw 64, and use OS_CHIP_EXT to reach 88.
 *
 * THE GAP HAS TO BE 24, NOT 16. ext_click_area grows all four sides, so two
 * chips 16 px apart with 12 px of reach each would overlap by 8 px and steal
 * taps from one another near the seam. 24 makes the hit areas meet exactly. */
#define OS_CHIP_H        64
#define OS_CHIP_EXT      ((OS_TOUCH_FLOOR - OS_CHIP_H) / 2)   /* 12 */

/* THE CORNERS ARE ROUNDED AND THE GLASS EATS WHAT IS UNDER THEM.
 *
 * In portrait the status bar and the navigation bar sit across the short edges
 * and the rounding only ever costs them empty ends. Sideways it does not work
 * out: Home hides the navigation bar (UI-DESIGN §5 gives its 96 px back to the
 * grid), so the bottom corners have app content in them, and the corner of a
 * tile is exactly what disappears.
 *
 * So every app root gets this back off both ends of the long axis. It is a
 * SAFE AREA, the same thing a phone with a notch keeps: content stays out of
 * the part of the panel that is not square.
 *
 * NOT MEASURED. Nobody has put a radius gauge on the glass, and the panel's
 * datasheet radius is not necessarily the visible one -- 20 px is what covers
 * the visible bite on this unit, which is a judgement made by looking. Adjust
 * it here, once, when somebody measures properly. */
#define OS_SAFE_CORNER   20
#define OS_CHIP_GAP      (OS_CHIP_EXT * 2)                    /* 24 */

/* THE PANEL HAS ROUNDED CORNERS, AND THEY EAT THE STATUS BAR.
 *
 * The screen is a rounded rectangle, so the top-left and top-right of a
 * full-width bar are not on the glass. The clock lost its hour digits and the
 * battery lost its percent sign -- on the device only, because nothing in the
 * simulator has a corner radius to clip against.
 *
 * 40 px is LILYGO's number for this panel, not ours: their own status bar runs
 * at 50 px tall with pad_hor 40 and their clock is not clipped. Ours is now the
 * same shape for the same reason. Any chrome that puts content in a top or
 * bottom corner needs this inset; anything centred does not.
 *
 * NOT A STYLE CHOICE. If the panel ever changes, this is measured again against
 * a device rather than adjusted until a screenshot looks right. */
#define OS_CORNER_INSET  40
#define OS_STATUSBAR_H   48   /* was 40: the text now clears the curve */

/* A scrolling list needs room after its final row so that the row can be
 * lifted above the rounded lower-left corner. Keep the rows at their original
 * horizontal positions; only the scroll end changes, and only in landscape. */
static inline void os_corner_list_end_apply(lv_obj_t *obj, int32_t portrait_pad)
{
    bool wide = lv_display_get_horizontal_resolution(NULL) >
                lv_display_get_vertical_resolution(NULL);
    int32_t want = wide ? OS_CORNER_INSET : portrait_pad;
    if (lv_obj_get_style_pad_bottom(obj, LV_PART_MAIN) != want)
        lv_obj_set_style_pad_bottom(obj, want, LV_PART_MAIN);
}

static inline void os_corner_list_end_resize(lv_event_t *e)
{
    os_corner_list_end_apply(lv_event_get_target(e),
                             (int32_t)(intptr_t)lv_event_get_user_data(e));
}

static inline void os_corner_list_end(lv_obj_t *obj, int32_t portrait_pad)
{
    lv_obj_add_event_cb(obj, os_corner_list_end_resize, LV_EVENT_SIZE_CHANGED,
                        (void *)(intptr_t)portrait_pad);
    os_corner_list_end_apply(obj, portrait_pad);
}

/* REACH THE FLOOR WITHOUT CHANGING THE DRAWING — §2's other half.
 *
 * "The visual size and the touch size are different numbers", and it is
 * Material's own rule: a 24 dp checkbox carries a 48 dp target. Pass the size
 * you just gave the object and this grows its HIT AREA to OS_TOUCH_FLOOR.
 *
 * TWO THINGS TO KNOW BEFORE REACHING FOR IT.
 *
 * §2 says padding first: a target that is big because the row around it is big
 * is also VISIBLY big, which is better. Use this only where the drawing must
 * stay small — a control sitting on a map, an icon inside a list row.
 *
 * And ext_click_area grows all four sides equally, so two controls closer than
 * twice the padding will overlap and steal each other's taps near the seam.
 * Check the gap. Contacts' two header buttons sit 8 px apart, which is why
 * they had to be spaced before either could reach. */
static inline void os_touch_reach(lv_obj_t *obj, int32_t w, int32_t h)
{
    int32_t need_w = (OS_TOUCH_FLOOR - w + 1) / 2;
    int32_t need_h = (OS_TOUCH_FLOOR - h + 1) / 2;
    int32_t pad = need_w > need_h ? need_w : need_h;
    if (obj != NULL && pad > 0) lv_obj_set_ext_click_area(obj, pad);
}
