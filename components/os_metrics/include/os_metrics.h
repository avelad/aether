/*
 * os_metrics — the numbers from UI-DESIGN §2, in one place, with no dependencies.
 *
 * WHY THIS EXISTS. The touch floor lived in three forms and none of them could
 * see the others: prose in UI-DESIGN §2, a `TOUCH_FLOOR` in the simulator's
 * checker, and nothing at all in the apps — where every list row was
 * `LV_SIZE_CONTENT`, so its height was whatever the text happened to need. A
 * rule the code cannot reference is a rule the code cannot follow.
 *
 * It is header-only and requires nothing, deliberately. The first attempt put
 * these in os_core.h, which would have made a swipe row — a leaf widget —
 * depend on the shell, the GNSS service and the board. A number about fingers
 * should not drag the operating system in behind it.
 *
 * A FINGERTIP IS 8 TO 10 MM AND DOES NOT SHRINK BECAUSE THE SCREEN DID. Both
 * major systems put the minimum in the same place — Material 48 dp = 7.62 mm,
 * Apple 44 pt = 7.0 mm — and this panel is 2x, so 1 dp is 2 px.
 */
#pragma once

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
