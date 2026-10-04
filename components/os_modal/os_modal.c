#include "os_modal.h"
#include "os_input.h"

#include "aether_font.h"

/* One at a time. The scrim owns the card, so closing is one delete. */
static lv_obj_t *s_scrim;
static lv_obj_t *s_card;

/* How much chrome sits below a bottom sheet, in pixels. Told to us by the
 * shell — see os_modal_set_bottom_inset(). */
static int32_t s_bottom_inset;

static void place_sheet(void)
{
    if (s_card == NULL) return;
    lv_obj_align(s_card, LV_ALIGN_BOTTOM_MID, 0, -s_bottom_inset);
}

void os_modal_set_bottom_inset(int32_t px)
{
    if (px < 0) px = 0;
    if (px == s_bottom_inset) return;
    s_bottom_inset = px;
    place_sheet();          /* an open sheet moves with it */
}

/* THE CARD'S CEILING, which UI-DESIGN §17 left open.
 *
 * The old modals were all percentages — 84, 86, 88, 92 % — and a percentage is
 * fine in portrait and absurd sideways: 84 % of a landscape panel is 900 px
 * across, a line length nobody reads. This is 640 px, about 51 mm, roughly the
 * width of a phone and around 70 characters at today's 16 px face. The
 * percentage still applies in portrait, where it is the smaller of the two. */
#define MODAL_MAX_W   640
#define MODAL_PCT_W    92

/* One radius, one colour, one scrim, chosen from the five that existed rather
 * than invented: 16 is the largest of the four radii in use, 1c2128 is the card
 * colour three of the five already had, and 60 % is the middle scrim. */
#define MODAL_RADIUS   16
#define MODAL_BG       0x1c2128
#define MODAL_SCRIM_OPA LV_OPA_60

static void scrim_clicked(lv_event_t *e)
{
    /* Only a tap on the scrim ITSELF closes. A tap that landed on the card
     * bubbles up to here too, and closing on that would make every button
     * inside dismiss the thing it is trying to operate. */
    if (lv_event_get_target(e) != lv_event_get_current_target(e)) return;
    os_modal_close();
}

lv_obj_t *os_modal_open(os_modal_pos_t pos)
{
    os_modal_close();

    s_scrim = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_scrim);
    lv_obj_set_size(s_scrim, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_scrim, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_scrim, MODAL_SCRIM_OPA, LV_PART_MAIN);
    lv_obj_set_scrollable(s_scrim, false);
    /* Clickable for two reasons: it is the dismiss target, and it is what stops
     * the screen behind from being operated through the modal. Without it a
     * "modal" is a picture of one. */
    lv_obj_set_clickable(s_scrim, true);
    lv_obj_add_event_cb(s_scrim, scrim_clicked, LV_EVENT_CLICKED, NULL);

    lv_obj_t *card = lv_obj_create(s_scrim);
    /* THE ONE LINE THIS WHOLE COMPONENT EXISTS FOR. Nothing parented to
     * lv_layer_top() inherits the theme's font, and every card ever opened
     * descends from this object — so it is set once, here, instead of being
     * remembered nine times out of twelve. */
    lv_obj_set_style_text_font(card, &aether_font_16, LV_PART_MAIN);

    lv_obj_set_width(card, LV_PCT(MODAL_PCT_W));
    lv_obj_set_style_max_width(card, MODAL_MAX_W, LV_PART_MAIN);
    lv_obj_set_height(card, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(card, lv_color_hex(MODAL_BG), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(card, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(card, MODAL_RADIUS, LV_PART_MAIN);
    lv_obj_set_style_pad_all(card, 32, LV_PART_MAIN);   /* §6: the screen margin */
    lv_obj_set_style_pad_row(card, 24, LV_PART_MAIN);   /* §6: between controls */
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    /* TALLER THAN THE SCREEN MEANS SCROLLABLE, NOT LOST.
     *
     * The card is SIZE_CONTENT and the scrim behind it is a fixed 100%, so a
     * card with more in it than the screen is tall simply hung past the bottom
     * with no way to reach it -- and the scrim, being fixed, could not scroll
     * to it either. Sideways this is most of them: the sweep found it in the
     * Camera, the Gallery and the Stopwatch, all reporting the same 109 px of
     * unreachable card.
     *
     * Capped at the scrim and allowed to scroll itself. On a card that fits,
     * which is the common case, nothing changes: there is no overflow to
     * scroll. */
    lv_obj_set_style_max_height(card, LV_PCT(100), LV_PART_MAIN);
    lv_obj_set_scroll_dir(card, LV_DIR_VER);

    if (pos == OS_MODAL_SHEET) {
        /* Clear whatever is actually below it, which is NOT a constant.
         *
         * This used to be a flat -128, chosen to clear a 96 px navigation bar.
         * The bar is not always there: it HIDES ON HOME (UI-DESIGN §5, so the
         * grid gets its 96 px back) and sideways it is a rail down the right,
         * with nothing under the sheet at all. In both of those the sheet
         * floated a bar's height above an empty edge — reported as "there is a
         * margin, and on Home there is no rail for it to be about".
         *
         * The shell tells us the number; here we only honour it. Flush against
         * the chrome, with no extra gap: the sheet sits ON the bar the way it
         * does on every phone, and on Home it sits on the bottom of the glass. */
        s_card = card;
        place_sheet();
    } else {
        lv_obj_align(card, LV_ALIGN_CENTER, 0, 0);
    }
    os_input_set_overlay(s_scrim);
    return card;
}

void os_modal_close(void)
{
    if (s_scrim == NULL) return;
    os_input_set_overlay(NULL);
    lv_obj_delete(s_scrim);
    s_scrim = NULL;
    s_card = NULL;
}

bool os_modal_is_open(void) { return s_scrim != NULL; }
