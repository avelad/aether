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
 * A MINIMUM, NOT A HEIGHT. Rows stay `LV_SIZE_CONTENT` so a two-line row still
 * gets its second line; this puts a floor under the result. */
#define OS_ROW_MIN       96

/* Primary actions, and anything used while walking. 9.0 mm. */
#define OS_TOUCH_COMFY  112

/* Two controls closer than this merge under a thumb. 1.3 mm. */
#define OS_TOUCH_GAP     16
