/*
 * os_modal — a card over a scrim, on the top layer, done once.
 *
 * WHY THIS EXISTS, from UI-DESIGN §11: there were five modals in this OS and
 * they agreed on nothing. Five widths, four radii, three card colours, three
 * scrim opacities, and two with no scrim at all. Not one of those differences
 * was a decision — they are the residue of starting from a blank
 * `lv_obj_create(lv_layer_top())` five times.
 *
 * Two of them were not merely inconsistent:
 *
 *   A MODAL WITH NO SCRIM IS NOT MODAL. Settings' PIN box and the Calculator's
 *   menu left the screen behind them live and touchable.
 *
 *   THE SCRIM IS ALSO THE WAY OUT. Where there was one, tapping it closed the
 *   modal; where there was not, the only way out was a button.
 *
 * And one of them shipped broken: the PIN box pinned no font, so on the top
 * layer — where nothing inherits the theme's — "PIN (6 dígitos)" drew as
 * "PIN (6 d□gitos)". That was the FIFTH time the layer-top trap landed, with
 * the rule already written down in APP-PATTERN §3. A rule you have to remember
 * has been given four chances; this is the version that cannot be forgotten,
 * because the font is set on the root every card descends from.
 *
 * WHAT IT DOES NOT DO, from §14: it is not a configurable dialog. It hands back
 * a card and gets out of the way. The moment it starts taking a button list it
 * starts needing an escape hatch, and the escape hatch is what everyone uses.
 */
#pragma once

#include <stdbool.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    OS_MODAL_CENTRE,   /* a card in the middle — a question, a confirmation */
    OS_MODAL_SHEET,    /* a card against the bottom — a list of choices */
} os_modal_pos_t;

/* Open a modal and return the CARD to fill. Never NULL.
 *
 * The scrim, the card, the theme font, tap-outside-to-close and the teardown
 * all belong here. Fill the card with rows the way you would fill any
 * container; it is a flex column with the screen margin already applied.
 *
 * Opening while one is already open closes the first: there is one top layer
 * and two cards on it is never what anybody meant. */
lv_obj_t *os_modal_open(os_modal_pos_t pos);

/* Close whatever is open. Safe when nothing is. */
void os_modal_close(void);

/* Ask THIS, do not keep your own copy.
 *
 * BLE kept an `s_sheet` pointer and guarded its sort button with `if (s_sheet)
 * return;`. Dismissing the sheet by tapping the scrim closes it HERE — the app
 * never hears about it — so the pointer stayed non-NULL against a deleted
 * object and the button did nothing for the rest of the session. Reported by a
 * person: "tap sort, tap outside, tap sort again, nothing happens."
 *
 * The state lives in this component because the dismiss does. A caller keeping
 * a shadow of it is keeping a copy that only this file can invalidate. Hold the
 * CARD if you need to fill it — that pointer is yours for as long as you are
 * building — but ask this when you want to know whether one is open. */
/* How much chrome sits below a SHEET, in pixels — 96 for the navigation bar in
 * portrait, 0 when it is hidden and 0 sideways, where it is a rail at the side
 * and nothing is under the sheet at all.
 *
 * PUSHED BY THE SHELL RATHER THAN PULLED FROM IT, so this component keeps its
 * two dependencies (LVGL and the fonts) instead of taking on os_core — the same
 * reason os_metrics.h exists. os_core calls this whenever the bar hides, shows
 * or reflows; an already-open sheet moves with it.
 *
 * It was a hard-coded -128 until somebody noticed a sheet floating a bar's
 * height above an empty edge on Home. */
void os_modal_set_bottom_inset(int32_t px);

bool os_modal_is_open(void);

#ifdef __cplusplus
}
#endif
