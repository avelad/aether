#include "aether_font.h"
#include "aether_icons.h"
#include "os_metrics.h"
#include "os_lock.h"

#include <string.h>
#include <time.h>

#include "lvgl.h"
#include "nvs.h"
#include "os_i18n.h"
#include "os_palette.h"
#include "os_power.h"
#include "os_setup.h"
#include "os_notify.h"
#include "os_nowplaying.h"
#include "os_time.h"
#include "os_input.h"
#include "board.h"
#include "os_ui.h"

#define PIN_MAX 8

#include "os_lock_i18n_L.inc"

#define C_LOCK 0x101826 /* the lock screen without a wallpaper */

static const char *L(int id)
{
    const char *s = L_STR[os_i18n_lang()][id];
    return s ? s : L_STR[OS_LANG_EN][id];
}

static char s_pin[PIN_MAX + 1];
static bool s_locked;

static lv_obj_t *s_overlay;
static lv_obj_t *s_clock;
static lv_obj_t *s_date;
static lv_timer_t *s_timer;
static lv_obj_t *s_dots[PIN_MAX];
static int s_dot_count;
static char s_entry[PIN_MAX + 1];
static int s_entry_len;
static lv_obj_t *s_pin_hint;
static lv_obj_t *s_pin_page, *s_pin_column, *s_pin_header, *s_dots_box, *s_pin_back;
static bool s_pin_active;
static bool s_pin_error;
static uint32_t s_notes_revision;
static void sync_notifications(void);
static void overlay_reflow_cb(lv_event_t *e);
static void pin_feedback_layout(void);
static void pin_reflow_cb(lv_event_t *e);
static void build_pin_page(void);
static void show_overview(void);
static void begin_unlock(void);

/* --- lock screen UI --- */

static void tick_cb(lv_timer_t *t)
{
    (void)t;
    if (s_clock == NULL) {
        return;
    }
    char b[24];
    os_time_clock(b, sizeof(b));
    lv_label_set_text(s_clock, b);
    os_time_date(b, sizeof(b));
    lv_label_set_text(s_date, b);
    if (s_notes_revision != os_notify_revision()) {
        sync_notifications();
        overlay_reflow_cb(NULL);
    }
}

static void refresh_dots(void)
{
    for (int i = 0; i < s_dot_count; i++) {
        lv_obj_set_style_bg_color(
            s_dots[i], lv_color_hex(i < s_entry_len ? OS_C_WHITE : OS_C_LINE), LV_PART_MAIN);
    }
}

/* One digit, from wherever it came. The drawn keypad and the physical
 * keyboard's number row are the same act and must not be two copies of this
 * -- the second copy is where "the pad locks out after six but the keyboard
 * does not" comes from. */
static void take_digit(char d)
{
    int pin_len = (int)strlen(s_pin);
    if (!s_pin_active || !os_power_screen_is_on() || !pin_len) {
        return;
    }
    if (s_entry_len >= pin_len || s_entry_len >= PIN_MAX) {
        return;
    }
    if (s_entry_len == 0 && s_pin_hint) {
        s_pin_error = false;
        lv_label_set_text(s_pin_hint, L(L_ENTER_PIN));
        lv_obj_set_style_text_color(s_pin_hint, lv_color_hex(OS_C_DIM), LV_PART_MAIN);
        pin_feedback_layout();
    }
    s_entry[s_entry_len++] = d;
    s_entry[s_entry_len] = '\0';
    refresh_dots();
    if (s_entry_len != pin_len) {
        return;
    }
    if (strcmp(s_entry, s_pin) == 0) {
        os_lock_unlock();
    } else {
        s_entry_len = 0;
        s_entry[0] = '\0';
        refresh_dots();
        if (s_pin_hint) {
            s_pin_error = true;
            lv_label_set_text(s_pin_hint, L(L_PIN_BAD));
            lv_obj_set_style_text_color(s_pin_hint, lv_color_hex(OS_C_BAD), LV_PART_MAIN);
            pin_feedback_layout();
        }
    }
}

static void digit_cb(lv_event_t *e)
{
    const char *d = (const char *)lv_event_get_user_data(e);
    take_digit(d[0]);
}

static void take_del(void)
{
    if (!s_pin_active || !os_power_screen_is_on() || s_entry_len == 0) {
        return;
    }
    s_entry[--s_entry_len] = '\0';
    refresh_dots();
}

static void del_cb(lv_event_t *e)
{
    (void)e;
    take_del();
}

/* Claim every key while locked. Enter/Up is the accessory equivalent of
 * swiping; digits belong only to the explicit PIN phase. */
static bool lock_key(int key, char ch)
{
    if (!s_locked) {
        return false;
    }
    if (!os_power_screen_is_on()) {
        return true;
    }
    if (!s_pin_active) {
        if (key == BOARD_KEY_ENTER || key == BOARD_KEY_UP) {
            begin_unlock();
        }
    } else if (key == BOARD_KEY_ESC) {
        show_overview();
    } else if (key == BOARD_KEY_CHAR && ch >= '0' && ch <= '9') {
        take_digit(ch);
    } else if (key == BOARD_KEY_BACKSPACE) {
        take_del();
    }
    return true;
}

static void overlay_gesture_cb(lv_event_t *e)
{
    (void)e;
    if (!s_pin_active && lv_indev_get_gesture_dir(lv_indev_active()) == LV_DIR_TOP) {
        lv_indev_wait_release(lv_indev_active());
        begin_unlock();
    }
}

static lv_obj_t *s_head;    /* overview clock, previews and media */
/* Sized by the reflow, not by a percentage: s_head is LV_SIZE_CONTENT, and a
 * percentage width inside a content-sized parent is circular. LVGL resolves it
 * by collapsing the child -- which is exactly how the music bar came out as a
 * 400 px blue rectangle with no text in it. Caught in the simulator. */
static lv_obj_t *s_notes_box;
static lv_obj_t *s_np_bar;
static lv_obj_t *s_spacer;   /* pushes the bar and the hint to the bottom */
static lv_obj_t *s_clock_row, *s_footer, *s_hint;

static void pin_feedback_layout(void)
{
    if (!s_pin_hint || !s_dots_box) {
        return;
    }
    bool wide = lv_obj_get_width(s_pin_page) > lv_obj_get_height(s_pin_page);
    lv_obj_set_hidden(s_dots_box, wide && s_pin_error);
    lv_obj_set_width(s_pin_hint, wide && !s_pin_error ? LV_SIZE_CONTENT : 400);
    lv_obj_set_style_max_height(
        s_pin_hint, wide ? aether_font_20.line_height : 2 * aether_font_26.line_height, 0);
}

static void pin_reflow_cb(lv_event_t *e)
{
    (void)e;
    if (!s_pin_page) {
        return;
    }
    bool wide = lv_obj_get_width(s_pin_page) > lv_obj_get_height(s_pin_page);
    /* The landscape keypad stays 496 px high; a 25 px inline header fits
     * above it on the shorter 540 px panel. Portrait reserves two error lines
     * so incorrect attempts never move the keys under a finger. */
    lv_obj_set_size(s_pin_column, 400, wide ? 529 : 612);
    lv_obj_set_style_pad_row(s_pin_column, wide ? 8 : 24, 0);
    lv_obj_set_size(s_pin_header, 400, wide ? 25 : 92);
    lv_obj_set_flex_flow(s_pin_header, wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_pin_header, wide ? LV_FLEX_ALIGN_CENTER : LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER,
        LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(s_pin_header, 12, 0);
    lv_obj_set_style_pad_column(s_pin_header, 16, 0);
    lv_obj_set_style_text_font(s_pin_hint, wide ? &aether_font_20 : &aether_font_26, 0);
    pin_feedback_layout();
}

/* Where the portrait clock starts. At 64 px its digits touched the lower edge
 * of the V1 TFT's camera hole (photo), so there it starts 16 px
 * below the hole's safe top instead. */
static int32_t portrait_top(void)
{
    return os_ui_camera_cutout() ? OS_CUTOUT_SAFE_TOP + 16 : 64;
}

/* The overview has the same geometry whether or not a PIN is configured.
 * Privacy still controls the notification content, never the layout phase. */
static void layout_without_media(bool wide)
{
    lv_obj_set_flex_flow(s_overlay, wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(s_overlay, 24, 0);
    lv_obj_set_style_pad_top(s_overlay, wide ? 24 : portrait_top(), 0);
    lv_obj_set_style_pad_bottom(s_overlay, 24, 0);
    lv_obj_set_style_pad_column(s_overlay, wide ? 48 : 0, 0);
    lv_obj_set_style_pad_row(s_overlay, 8, 0);
    lv_obj_set_flex_align(s_overlay, wide ? LV_FLEX_ALIGN_CENTER : LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
        LV_FLEX_ALIGN_CENTER);
    int avail = lv_obj_get_content_width(s_overlay);
    int w = wide ? avail / 2 - 24 : avail;
    lv_obj_t *notes_parent = wide ? s_overlay : s_head;
    if (lv_obj_get_parent(s_notes_box) != notes_parent) {
        lv_obj_set_parent(s_notes_box, notes_parent);
    }
    lv_obj_move_to_index(s_notes_box, 1);
    lv_obj_set_size(s_head, w, wide ? LV_SIZE_CONTENT : LV_PCT(100));
    lv_obj_set_style_pad_row(s_head, 8, 0);
    lv_obj_set_flex_align(s_head, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_width(s_notes_box, w);
    lv_obj_set_style_pad_top(s_notes_box, 14, 0);
    lv_obj_set_style_max_height(s_notes_box, LV_COORD_MAX, 0);
    lv_obj_set_scrollable(s_notes_box, false);
    lv_obj_set_flex_grow(s_clock_row, 0);
    lv_obj_set_style_pad_row(s_clock_row, 8, 0);
    lv_obj_set_size(s_clock_row, w, aether_display_48.line_height + 8 + aether_font_20.line_height);
    lv_obj_set_style_text_font(s_date, &aether_font_20, 0);
    lv_obj_set_hidden(s_spacer, false);
    lv_obj_set_flex_grow(s_spacer, wide ? 0 : 1);
    lv_obj_set_style_pad_row(s_footer, 8, 0);
    lv_obj_set_size(s_footer, w, 24 + aether_font_26.line_height + 32);
    lv_obj_set_style_text_align(s_hint, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_style_pad_top(s_hint, 24, 0);
    lv_obj_set_style_pad_bottom(s_hint, 32, 0);
    lv_obj_set_width(s_hint, LV_SIZE_CONTENT);
}

static void overlay_reflow_cb(lv_event_t *e)
{
    (void)e;
    if (!s_overlay) {
        return;
    }
    bool wide = lv_obj_get_width(s_overlay) > lv_obj_get_height(s_overlay);
    bool music = s_np_bar && !lv_obj_is_hidden(s_np_bar);
    if (!music) {
        layout_without_media(wide);
        return;
    }
    if (lv_obj_get_parent(s_notes_box) != s_head) {
        lv_obj_set_parent(s_notes_box, s_head);
    }
    lv_obj_move_to_index(s_notes_box, 1);
    const int gap = wide ? 8 : 24;
    lv_obj_set_flex_flow(s_overlay, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(s_overlay, wide ? 20 : 24, 0);
    lv_obj_set_style_pad_top(s_overlay, wide ? 20 : portrait_top(), 0);
    lv_obj_set_style_pad_bottom(s_overlay, wide ? 20 : 24, 0);
    lv_obj_set_style_pad_column(s_overlay, 0, 0);
    lv_obj_set_style_pad_row(s_overlay, 0, 0);
    lv_obj_set_flex_align(s_overlay, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    int w = lv_obj_get_content_width(s_overlay);
    int head_h = lv_obj_get_content_height(s_overlay);
    lv_obj_set_size(s_head, w, head_h);
    lv_obj_set_style_pad_row(s_head, gap, 0);
    lv_obj_set_flex_align(s_head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_width(s_notes_box, w);
    lv_obj_set_width(s_np_bar, w);
    lv_obj_set_style_margin_top(s_np_bar, 0, 0);
    int clock_block = aether_display_48.line_height + aether_font_26.line_height + (wide ? 8 : 10);
    lv_obj_set_size(s_clock_row, w, clock_block);
    lv_obj_set_flex_grow(s_clock_row, wide ? 1 : 0);
    lv_obj_set_style_pad_row(s_clock_row, wide ? 8 : 10, 0);
    lv_obj_set_style_text_font(s_date, &aether_font_26, 0);
    lv_obj_set_style_pad_row(s_footer, 0, 0);
    lv_obj_set_style_text_align(s_hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_top(s_hint, wide ? 0 : 4, 0);
    lv_obj_set_style_pad_bottom(s_hint, wide ? 0 : 4, 0);
    lv_obj_set_width(s_hint, w);
    int footer_h = aether_font_26.line_height + (wide ? 0 : 8);
    lv_obj_set_size(s_footer, w, footer_h);
    int notes_h = head_h - clock_block - lv_obj_get_height(s_np_bar) - footer_h - gap * (wide ? 3 : 4);
    lv_obj_set_style_pad_top(s_notes_box, 0, 0);
    lv_obj_set_style_max_height(s_notes_box, LV_MAX(64, notes_h), 0);
    lv_obj_set_scrollable(s_notes_box, true);
    lv_obj_set_scroll_dir(s_notes_box, LV_DIR_VER);
    lv_obj_set_hidden(s_spacer, wide);
    lv_obj_set_flex_grow(s_spacer, wide ? 0 : 1);
}

/* THE PIN KEY, and why it is the COMFORTABLE number and not the floor.
 *
 * It was 52 x 52 — 4.2 mm against a fingertip of 8 to 10, and eleven of them
 * 14 px apart. §2 puts the floor at 88 and reserves 112 for "primary actions,
 * anything used while walking", which is this key exactly: a PIN is typed in
 * the rain, one-handed, in a hurry, and a wrong digit costs the whole entry.
 *
 * Nothing was forcing 52. The grid was pinned to 200 px wide for no stated
 * reason; three 112 px keys and two 16 px gaps is 368 px, on a panel 540 px
 * across, and the four rows fit the height with room to spare.
 *
 * WHY NOBODY CAUGHT IT. --audit-touch never saw this screen: harness_unlock()
 * dismisses the lock before every check so the rest of the sweep can get past
 * it, which the mockup called out and nothing acted on. The checker now walks
 * the lock screen FIRST, before unlocking. */
#define PIN_KEY OS_TOUCH_COMFY

/* ------------------------------------------------- notifications ----------
 *
 * WHAT A STRANGER HOLDING THIS DEVICE GETS TO READ.
 *
 * Without a PIN there is nothing to protect: the device is one swipe from
 * open, so hiding the text would be theatre. The card shows what arrived and
 * tapping it unlocks and goes there, which is the whole point of putting it
 * here.
 *
 * With a PIN, the same cards say WHO and HOW MANY and never WHAT. That is a
 * deliberate middle: a locked device still tells you there are two Meshtastic
 * messages waiting, and still does not read them out to whoever picked it up.
 * It is not silence -- the app name and the count do leak that somebody wrote
 * to you -- and that trade was chosen rather than fallen into.
 *
 * Three at most. A lock screen is a glance, and the fourth card is where a
 * glance turns into a list. */
#define LOCK_NOTES_MAX 3

static void note_tap_cb(lv_event_t *e)
{
    const uint32_t id = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    /* Unlock FIRST: os_notify_activate() asks the shell to bring the app
     * forward, and opening an app underneath a lock overlay would hide it. */
    os_lock_unlock();
    os_notify_activate_id(id);
}

/* One card: an app-coloured dot, then a line of text. */
static lv_obj_t *note_card(lv_obj_t *parent, const char *app_id)
{
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_width(card, LV_PCT(100));       /* of the box, which has one */
    lv_obj_set_height(card, LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(card, s_pin[0] ? 64 : OS_TOUCH_FLOOR + 8, LV_PART_MAIN);
    /* A WASH, NOT A COLOUR. OS_C_CARD was invisible here: this overlay's
     * background is C_LOCK, a blue-tinted dark of almost the same
     * luminance, so the card and the screen behind it measured the same and
     * the panel simply did not appear -- the cards read as loose text. White
     * at low opacity lightens whatever is under it, which is the property
     * wanted, and it survives a change to the backdrop. */
    lv_obj_set_style_bg_color(card, lv_color_hex(OS_C_WHITE), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(card, LV_OPA_10, LV_PART_MAIN);
    lv_obj_set_style_border_width(card, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(card, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_all(card, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_column(card, 9, LV_PART_MAIN);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(card, false);

    lv_obj_t *dot = lv_obj_create(card);
    lv_obj_set_size(dot, 10, 10);
    lv_obj_set_style_radius(dot, 5, LV_PART_MAIN);
    lv_obj_set_style_bg_color(dot, lv_color_hex(os_notify_app_color(app_id)), LV_PART_MAIN);
    lv_obj_set_style_border_width(dot, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(dot, false);
    /* Not clickable, so it cannot swallow a tap meant for the card -- the
     * exact fault that made the now-playing row dead in its middle. */
    lv_obj_set_clickable(dot, false);
    return card;
}

static lv_obj_t *card_text(lv_obj_t *card, const char *text, uint32_t colour)
{
    lv_obj_t *l = lv_label_create(card);
    lv_label_set_text(l, text);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_flex_grow(l, 1);
    lv_obj_set_width(l, 0);
    const lv_font_t *font = s_pin[0] ? &aether_font_20 : &aether_font_26;
    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    /* A preview, not a message reader: at most two lines, including sideways. */
    lv_obj_set_style_max_height(l, font->line_height * 2, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), LV_PART_MAIN);
    return l;
}

typedef struct {
    uint32_t id;
    char app[OS_NOTE_ID_LEN];
    lv_obj_t *card, *label;
} lock_note_t;
static lock_note_t s_cards[LOCK_NOTES_MAX];
static int s_card_count;

/* Reconcile only the cards, never the keypad or partial PIN. Identities survive
 * ring compaction; unchanged cards also survive posts/reordering under a finger. */
/* With a PIN set the lock shows one card per app and a count, never the
 * text; without one, one card per notification. */
static int notes_collect(
    bool has_pin, lock_note_t *next, char (*text)[OS_NOTE_TITLE_LEN + OS_NOTE_BODY_LEN + 4], int *counts)
{
    const int total = os_notify_count();
    int n = 0;
    for (int i = 0; i < total; i++) {
        os_note_view_t v;
        if (!os_notify_at(i, &v) || (!has_pin && n == LOCK_NOTES_MAX)) {
            break;
        }
        if (!has_pin) {
            next[n].id = v.id;
            strlcpy(next[n].app, v.app_id, sizeof next[n].app);
            snprintf(text[n], sizeof text[n], v.body[0] ? "%s: %s" : "%s", v.title, v.body);
            n++;
            continue;
        }
        int g = 0;
        while (g < n && strcmp(next[g].app, v.app_id) != 0) {
            g++;
        }
        if (g == n && n == LOCK_NOTES_MAX) {
            continue;
        }
        if (g == n) {
            strlcpy(next[n].app, v.app_id, sizeof next[n].app);
            n++;
        }
        counts[g]++;
    }
    return n;
}
/* Reuse the card already showing this entry, or make one. */
static void note_place(lock_note_t *note, bool has_pin, const char *text)
{
    for (int k = 0; k < s_card_count; k++) {
        bool same = has_pin ? !strcmp(note->app, s_cards[k].app) : note->id == s_cards[k].id;
        if (s_cards[k].card && same) {
            note->card = s_cards[k].card;
            note->label = s_cards[k].label;
            s_cards[k].card = NULL;
            lv_label_set_text(note->label, text);
            return;
        }
    }
    note->card = note_card(s_notes_box, note->app);
    note->label = card_text(note->card, text, has_pin ? OS_C_DIM : OS_C_TEXT);
    if (has_pin) {
        lv_obj_set_clickable(note->card, false);
    } else {
        lv_obj_add_event_cb(note->card, note_tap_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)note->id);
    }
}
static void sync_notifications(void)
{
    if (!s_notes_box) {
        return;
    }
    const bool has_pin = s_pin[0] != '\0';
    lock_note_t next[LOCK_NOTES_MAX] = {0};
    char text[LOCK_NOTES_MAX][OS_NOTE_TITLE_LEN + OS_NOTE_BODY_LEN + 4] = {{0}};
    int counts[LOCK_NOTES_MAX] = {0};
    const int n = notes_collect(has_pin, next, text, counts);
    for (int i = 0; i < n; i++) {
        if (has_pin) {
            snprintf(text[i], sizeof text[i], LV_SYMBOL_EYE_CLOSE "  %s  ·  %d",
                os_notify_app_name(next[i].app), counts[i]);
        }
        note_place(&next[i], has_pin, text[i]);
        lv_obj_move_to_index(next[i].card, i);
    }
    for (int i = 0; i < s_card_count; i++) {
        if (s_cards[i].card) {
            lv_obj_delete(s_cards[i].card);
        }
    }
    memcpy(s_cards, next, sizeof s_cards);
    s_card_count = n;
    lv_obj_set_hidden(s_notes_box, n == 0);
    s_notes_revision = os_notify_revision();
}

static void build_notifications(lv_obj_t *head)
{
    s_notes_box = lv_obj_create(head);
    lv_obj_remove_style_all(s_notes_box);
    lv_obj_set_height(s_notes_box, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_notes_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_notes_box, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_top(s_notes_box, 14, LV_PART_MAIN);
    lv_obj_set_scrollable(s_notes_box, false);
    lv_obj_set_clickable(s_notes_box, false);
    sync_notifications();
}

static void build_keypad(lv_obj_t *head, lv_obj_t *parent)
{
    lv_obj_t *dots = lv_obj_create(head);
    s_dots_box = dots;
    lv_obj_set_size(dots, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(dots, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(dots, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(dots, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(dots, 12, LV_PART_MAIN);
    lv_obj_set_flex_flow(dots, LV_FLEX_FLOW_ROW);
    lv_obj_set_scrollable(dots, false);
    s_dot_count = (int)strlen(s_pin);
    for (int i = 0; i < s_dot_count && i < PIN_MAX; i++) {
        lv_obj_t *d = lv_obj_create(dots);
        lv_obj_set_size(d, 16, 16);   /* in proportion to a 112 px key */
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_bg_color(d, lv_color_hex(OS_C_LINE), LV_PART_MAIN);
        lv_obj_set_style_border_width(d, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(d, 0, LV_PART_MAIN);
        lv_obj_set_clickable(d, false);
        lv_obj_set_scrollable(d, false);
        s_dots[i] = d;
    }

    static const char *DIGITS[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9"};
    lv_obj_t *grid = lv_obj_create(parent);
    lv_obj_set_size(grid, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(grid, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(grid, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(grid, 0, LV_PART_MAIN);
    /* §2's gap: two controls closer than 16 px merge under a thumb. */
    lv_obj_set_style_pad_row(grid, OS_TOUCH_GAP, LV_PART_MAIN);
    lv_obj_set_style_pad_column(grid, OS_TOUCH_GAP, LV_PART_MAIN);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    /* Three keys and two gaps. It was 200 px wide, which is what forced the
     * 52 px key in the first place. */
    lv_obj_set_width(grid, PIN_KEY * 3 + OS_TOUCH_GAP * 2);
    lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(grid, false);

    for (int i = 0; i < 11; i++) {
        lv_obj_t *b = lv_button_create(grid);
        lv_obj_set_size(b, PIN_KEY, PIN_KEY);
        lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_bg_color(b, lv_color_hex(OS_C_BTN), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
        lv_obj_t *l = lv_label_create(b);
        /* §7's `title`. A 16 px digit in a 112 px circle reads as a mistake —
         * the key grew and the number in it did not. */
        lv_obj_set_style_text_font(l, &aether_font_32, LV_PART_MAIN);
        if (i < 9) {
            lv_label_set_text(l, DIGITS[i]);
            lv_obj_add_event_cb(b, digit_cb, LV_EVENT_CLICKED, (void *)DIGITS[i]);
        } else if (i == 9) {
            /* INVISIBLE, NOT HIDDEN. LV_OBJ_FLAG_HIDDEN takes the object out of
             * the flex layout entirely, so the last row became [0][del] and
             * centred itself — putting the zero under the 1, where no keypad on
             * earth puts it. Transparent and unclickable keeps the column. */
            lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, LV_PART_MAIN);
            lv_obj_set_clickable(b, false);
            /* And empty. A label with no text set draws LVGL's own "Text",
             * which nobody saw while the spacer was hidden. */
            lv_label_set_text(l, "");
        } else {
            lv_label_set_text(l, "0");
            lv_obj_add_event_cb(b, digit_cb, LV_EVENT_CLICKED, (void *)"0");
        }
        lv_obj_center(l);
    }
    /* Delete key after 0. */
    lv_obj_t *del = lv_button_create(grid);
    lv_obj_set_size(del, PIN_KEY, PIN_KEY);
    lv_obj_set_style_radius(del, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(del, lv_color_hex(OS_C_BTN), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(del, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(del, del_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *dl = lv_label_create(del);
    lv_obj_set_style_text_font(dl, &aether_font_32, LV_PART_MAIN);
    lv_label_set_text(dl, LV_SYMBOL_BACKSPACE);
    lv_obj_center(dl);
}

static void back_cb(lv_event_t *e)
{
    (void)e;
    show_overview();
}

static void build_pin_page(void)
{
    s_pin_page = lv_obj_create(lv_layer_top());
    lv_obj_set_style_text_font(s_pin_page, &aether_font_26, 0);
    lv_obj_set_size(s_pin_page, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_pin_page, lv_color_hex(C_LOCK), 0);
    lv_obj_set_style_bg_opa(s_pin_page, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_pin_page, 0, 0);
    lv_obj_set_style_radius(s_pin_page, 0, 0);
    lv_obj_set_style_pad_all(s_pin_page, 0, 0);
    lv_obj_set_scrollable(s_pin_page, false);
    lv_obj_set_gesture_bubble(s_pin_page, false);
    lv_obj_set_flex_flow(s_pin_page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_pin_page, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_pin_column = lv_obj_create(s_pin_page);
    lv_obj_remove_style_all(s_pin_column);
    lv_obj_set_scrollable(s_pin_column, false);
    lv_obj_set_clickable(s_pin_column, false);
    lv_obj_set_flex_flow(s_pin_column, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_pin_column, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_pin_header = lv_obj_create(s_pin_column);
    lv_obj_remove_style_all(s_pin_header);
    lv_obj_set_scrollable(s_pin_header, false);
    lv_obj_set_clickable(s_pin_header, false);
    s_pin_hint = lv_label_create(s_pin_header);
    lv_label_set_long_mode(s_pin_hint, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(s_pin_hint, LV_TEXT_ALIGN_CENTER, 0);
    build_keypad(s_pin_header, s_pin_column);
    s_pin_back = lv_button_create(s_pin_page);
    lv_obj_set_ignore_layout(s_pin_back, true);
    lv_obj_set_pos(s_pin_back, OS_CORNER_INSET, OS_CORNER_INSET);
    lv_obj_set_size(s_pin_back, OS_ROW_MIN, OS_ROW_MIN);
    lv_obj_set_style_radius(s_pin_back, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_pin_back, lv_color_hex(OS_C_BTN), 0);
    lv_obj_set_style_shadow_width(s_pin_back, 0, 0);
    lv_obj_add_event_cb(s_pin_back, back_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *label = lv_label_create(s_pin_back);
    lv_obj_set_style_text_font(label, &aether_icons_28, 0);
    lv_label_set_text(label, AETHER_SYM_BACK);
    lv_obj_center(label);
    lv_obj_add_event_cb(s_pin_page, pin_reflow_cb, LV_EVENT_SIZE_CHANGED, NULL);
    pin_reflow_cb(NULL);
}

static void reset_entry(void)
{
    memset(s_entry, 0, sizeof s_entry);
    s_entry_len = 0;
    s_pin_error = false;
    refresh_dots();
    if (s_pin_hint) {
        lv_label_set_text(s_pin_hint, L(L_ENTER_PIN));
        lv_obj_set_style_text_color(s_pin_hint, lv_color_hex(OS_C_DIM), 0);
        pin_feedback_layout();
    }
}

static void show_overview(void)
{
    s_pin_active = false;
    reset_entry();
    if (s_pin_page) {
        lv_obj_set_hidden(s_pin_page, true);
    }
    if (s_overlay) {
        lv_obj_set_hidden(s_overlay, false);
        lv_obj_move_foreground(s_overlay);
    }
}

static void begin_unlock(void)
{
    if (!s_locked || !os_power_screen_is_on()) {
        return;
    }
    if (!s_pin[0]) {
        os_lock_unlock();
        return;
    }
    if (!s_pin_page) {
        build_pin_page();
    }
    reset_entry();
    s_pin_active = true;
    lv_obj_set_hidden(s_overlay, true);
    lv_obj_set_hidden(s_pin_page, false);
    lv_obj_move_foreground(s_pin_page);
}

/* The screen is already dark when power calls this. Reset while it is dark;
 * the wake path resets again before lighting the panel. Neither acknowledges
 * notifications or reports an unlock. */
static void on_sleep(void)
{
    os_ui_lock();
    if (s_locked) {
        show_overview();
    }
    os_ui_unlock();
}

static void show(void)
{
    if (s_overlay != NULL) {
        return;
    }

    os_notify_set_locked(true);
    os_input_hide();
    s_overlay = lv_obj_create(lv_layer_top());
    /* THE LAYER-TOP TRAP, APP-PATTERN §3. Nothing parented here inherits the
     * theme font, so without this the PIN prompt and every digit render in
     * LVGL's Montserrat — which has no Latin-1, and "Introduce el PIN" is fine
     * while "PIN (6 dígitos)" is not. Set on the root so the whole tree gets
     * it. */
    lv_obj_set_style_text_font(s_overlay, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_size(s_overlay, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_overlay, lv_color_hex(C_LOCK), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_overlay, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_overlay, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_overlay, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_overlay, 24, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_overlay, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_overlay, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(s_overlay, 8, LV_PART_MAIN);
    lv_obj_set_scrollable(s_overlay, false);
    /* LVGL walks UP from the pressed object while LV_OBJ_FLAG_GESTURE_BUBBLE is
     * set, and that flag is on by default for everything with a parent -- so a
     * gesture is delivered to the top-most ancestor, i.e. the layer, and never
     * to a handler sitting on a child. Clearing the flag here makes the walk
     * stop on this object, which is the only way it hears the swipe. */
    lv_obj_set_gesture_bubble(s_overlay, false);
    lv_obj_add_event_cb(s_overlay, overlay_gesture_cb, LV_EVENT_GESTURE, NULL);

    /* One information screen; authentication has its own page. */
    lv_obj_t *head = lv_obj_create(s_overlay);
    lv_obj_remove_style_all(head);
    lv_obj_set_size(head, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(head, 8, LV_PART_MAIN);
    lv_obj_set_scrollable(head, false);
    s_head = head;

    s_clock_row = lv_obj_create(head);
    lv_obj_remove_style_all(s_clock_row);
    lv_obj_set_clickable(s_clock_row, false);
    lv_obj_set_scrollable(s_clock_row, false);
    s_clock = lv_label_create(s_clock_row);
    lv_obj_set_style_text_color(s_clock, lv_color_hex(OS_C_WHITE), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_clock, &aether_display_48, LV_PART_MAIN);
    s_date = lv_label_create(s_clock_row);
    lv_obj_set_style_text_color(s_date, lv_color_hex(OS_C_DIM), LV_PART_MAIN);
    /* Localized: the date carries weekday and month names. */
    lv_obj_set_style_text_font(s_date, &aether_font_20, LV_PART_MAIN);

    lv_obj_set_flex_flow(s_clock_row, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_clock_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    build_notifications(head);

    /* Reused, not redrawn: the same bar Music and the control centre build, so
     * three places cannot disagree about what paused looks like. The full
     * variant carries previous and next, which is what a device in a pocket
     * needs from a locked screen. */
    /* THE MOCKUP PUTS THE MUSIC AT THE BOTTOM, and a content-sized column
     * cannot: everything packs at the top and a third of the screen is empty
     * under it. One growing spacer, and a real height on the block in the
     * reflow, is what turns a stack into a layout. */
    s_spacer = lv_obj_create(head);
    lv_obj_remove_style_all(s_spacer);
    lv_obj_set_width(s_spacer, 1);
    lv_obj_set_height(s_spacer, 0);
    lv_obj_set_scrollable(s_spacer, false);
    lv_obj_set_clickable(s_spacer, false);

    lv_obj_t *np = os_nowplaying_bar(head, false);
    s_np_bar = np;

    s_entry_len = 0;
    s_entry[0] = '\0';
    s_pin_error = false;
    s_footer = lv_obj_create(head);
    lv_obj_remove_style_all(s_footer);
    lv_obj_set_clickable(s_footer, false);
    lv_obj_set_scrollable(s_footer, false);
    lv_obj_set_flex_align(s_footer, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_flex_flow(s_footer, LV_FLEX_FLOW_COLUMN);
    s_hint = lv_label_create(s_footer);
    lv_label_set_text_fmt(s_hint, LV_SYMBOL_UP "  %s", L(L_SWIPE));
    lv_obj_set_style_text_color(s_hint, lv_color_hex(OS_C_DIM), 0);
    lv_obj_add_event_cb(s_overlay, overlay_reflow_cb, LV_EVENT_SIZE_CHANGED, NULL);
    if (s_np_bar) {
        lv_obj_add_event_cb(s_np_bar, overlay_reflow_cb, LV_EVENT_VALUE_CHANGED, NULL);
        /* Rotation changes the card height after the overlay's first reflow.
         * Re-budget previews once that height is applied to the child. */
        lv_obj_add_event_cb(s_np_bar, overlay_reflow_cb, LV_EVENT_SIZE_CHANGED, NULL);
    }
    overlay_reflow_cb(NULL);

    s_timer = lv_timer_create(tick_cb, 1000, NULL);
    tick_cb(NULL);
    s_locked = true;
    os_input_set_key_sink(lock_key);
}

static void hide(void)
{
    os_input_set_key_sink(NULL);
    if (s_pin_page) {
        lv_obj_delete(s_pin_page);
        s_pin_page = NULL;
    }
    s_pin_active = false;
    if (s_timer != NULL) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
    if (s_overlay != NULL) {
        lv_obj_delete(s_overlay);
        s_overlay = NULL;
    }
    s_clock = s_date = s_head = NULL;
    /* Cleared with the rest: the reflow runs on size changes and would size
     * two freed objects. */
    s_notes_box = s_np_bar = s_spacer = NULL;
    s_clock_row = s_footer = s_hint = NULL;
    s_pin_column = s_pin_header = s_dots_box = s_pin_back = NULL;
    memset(s_cards, 0, sizeof s_cards);
    s_card_count = 0;
    s_pin_hint = NULL;
    s_dot_count = 0;
    memset(s_entry, 0, sizeof s_entry);
    s_entry_len = 0;
    s_locked = false;
    os_notify_set_locked(false);
}

/* --- public API --- */

void os_lock_lock(void)
{
    os_ui_lock();
    show();
    show_overview();
    os_ui_unlock();
}

static void (*s_unlock_notifier)(void);

void os_lock_set_unlock_notifier(void (*fn)(void))
{
    s_unlock_notifier = fn;
}

void os_lock_unlock(void)
{
    os_ui_lock();
    bool was = s_locked;
    hide();
    os_ui_unlock();
    /* Outside the UI lock, and only on a real transition: a listener that
     * posts a notification would otherwise re-enter the lock we are holding,
     * and unlocking something already unlocked is not an unlock. */
    if (was && s_unlock_notifier) {
        s_unlock_notifier();
    }
}

bool os_lock_is_locked(void)
{
    return s_locked;
}
bool os_lock_has_pin(void)
{
    return s_pin[0] != '\0';
}

bool os_lock_check_pin(const char *pin)
{
    if (!s_pin[0]) {
        return true;                 /* no PIN set: nothing to check */
    }
    return pin && strcmp(pin, s_pin) == 0;
}

bool os_lock_set_pin(const char *pin)
{
    if (pin == NULL) {
        pin = "";
    }
    if (strlen(pin) >= sizeof s_pin) {
        return false;
    }
    nvs_handle_t h;
    if (nvs_open("lock", NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    esp_err_t err = nvs_set_str(h, "pin", pin);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err != ESP_OK) {
        return false;
    }
    strlcpy(s_pin, pin, sizeof s_pin);
    return true;
}

void os_lock_init(void)
{
    nvs_handle_t h;
    if (nvs_open("lock", NVS_READONLY, &h) == ESP_OK) {
        size_t len = sizeof(s_pin);
        nvs_get_str(h, "pin", s_pin, &len);
        nvs_close(h);
    }
    /* The "en" key is not read. A device that has it in NVS simply gets a lock
     * screen, which is the point rather than a migration to write. */

    os_power_set_wake_cb(os_lock_lock);
    os_power_set_sleep_cb(on_sleep);
    os_lock_lock();
}
