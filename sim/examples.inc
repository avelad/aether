/* The examples of the documentation: each picture of docs/components/ is what
 * one of these functions draws, and the code beside it is the function's body
 * (tools/docs/site.mjs reads it from here). So they are written to be read: real
 * components, one statement a line, and nothing that is only for the picture.
 *
 *     aether_sim --shot examples <dir>      draws them all
 *     tools/docs/shoot-examples.sh          and puts them in docs/components/img/
 *
 * A name is the picture's: ex_button is button.png. */
#include "aether_font.h"
#include "aether_icons.h"
#include "os_box.h"
#include "os_button.h"
#include "os_chips.h"
#include "os_confirm.h"
#include "os_copy.h"
#include "os_dropdown.h"
#include "os_empty.h"
#include "os_field.h"
#include "os_fmt.h"
#include "os_item.h"
#include "os_label.h"
#include "os_loading.h"
#include "os_metrics.h"
#include "os_modal.h"
#include "os_notice.h"
#include "os_palette.h"
#include "os_signal.h"
#include "os_slider.h"
#include "os_switch.h"
#include "os_tabs.h"
#include "os_words.h"

#define C_ACCENT 0x2dd4bf

/* What the examples would do. */
#define EX_CB(name) \
    static void name(lv_event_t *e) \
    { \
        (void)e; \
    }
EX_CB(start_cb)
EX_CB(export_cb)
EX_CB(close_cb)
EX_CB(delete_cb)
EX_CB(save_cb)
EX_CB(add_cb)
EX_CB(search_cb)
EX_CB(copy_cb)
EX_CB(send_cb)
EX_CB(band_cb)
EX_CB(filter_cb)
EX_CB(sort_cb)
EX_CB(tab_cb)
EX_CB(open_cb)
EX_CB(period_cb)
EX_CB(level_cb)
EX_CB(alerts_cb)
EX_CB(sound_cb)
EX_CB(retry_cb)
EX_CB(clear_cb)

static void delete_yes(void *arg)
{
    (void)arg;
}

/* ---- Actions ---- */

static void ex_button(lv_obj_t *page)
{
    os_button_main(page, "Start scan", C_ACCENT, start_cb, NULL);
    os_button(page, "Export", export_cb, NULL);
    os_button_quiet(page, "Not now", close_cb, NULL);
    os_button_danger(page, "Delete", delete_cb, NULL);
}

static void ex_button_row(lv_obj_t *page)
{
    lv_obj_t *row = os_buttons(page);
    os_button(row, os_word(OS_W_CANCEL), close_cb, NULL);
    os_button_main(row, os_word(OS_W_SAVE), C_ACCENT, save_cb, NULL);
}

static void ex_button_symbol(lv_obj_t *page)
{
    lv_obj_t *button = os_button(page, "Send again", send_cb, NULL);
    os_button_set_icon(button, AETHER_SYM_REFRESH);
}

static void ex_button_disabled(lv_obj_t *page)
{
    lv_obj_t *button = os_button_main(page, "Start scan", C_ACCENT, start_cb, NULL);
    lv_obj_add_state(button, LV_STATE_DISABLED);
    os_label_wrap(page, "Choose a band first.", &aether_font_20, OS_C_DIM);
}

static void ex_button_icon(lv_obj_t *page)
{
    lv_obj_t *row = os_row(page, 24);
    os_button_icon(row, OS_FACE_AETHER, AETHER_SYM_ADD, C_ACCENT, add_cb, NULL);
    os_button_icon(row, OS_FACE_AETHER, AETHER_SYM_SEARCH, OS_C_BTN, search_cb, NULL);
}

static void ex_button_icon_small(lv_obj_t *page)
{
    lv_obj_t *card = os_card(page);
    lv_obj_t *row = os_row(card, OS_TOUCH_GAP);
    lv_obj_t *name = os_label(row, "Garden sensor", &aether_font_26, OS_C_TEXT);
    lv_obj_set_flex_grow(name, 1);
    os_button_icon_small(row, OS_FACE_AETHER, AETHER_SYM_COPY, OS_C_BTN, copy_cb, NULL);
}

static void ex_switch(lv_obj_t *page)
{
    lv_obj_t *card = os_card(page);
    os_switch_row(card, "Alerts", "When a battery is low", true, C_ACCENT, alerts_cb, NULL);
    os_switch_row(card, "Sound", NULL, false, C_ACCENT, sound_cb, NULL);
}

static void ex_chips(lv_obj_t *page)
{
    lv_obj_t *row = os_chips(page);
    os_chip(row, "433 MHz", true, C_ACCENT, band_cb, (void *)0);
    os_chip(row, "868 MHz", false, C_ACCENT, band_cb, (void *)1);
    os_chip(row, "915 MHz", false, C_ACCENT, band_cb, (void *)2);
}

static void ex_chips_more(lv_obj_t *page)
{
    lv_obj_t *row = os_chips(page);
    os_chip_icon(os_chip(row, "Favourites", true, C_ACCENT, band_cb, NULL), AETHER_SYM_STAR);
    os_chip_disable(os_chip(row, "2.4 GHz", false, C_ACCENT, band_cb, NULL));
}

/* ---- Navigation ---- */

static void ex_tabs(lv_obj_t *page)
{
    lv_obj_t *tabs = os_tabs(page, C_ACCENT);
    os_tab(tabs, "Devices", true, tab_cb, (void *)0);
    lv_obj_t *frames = os_tab(tabs, "Frames", false, tab_cb, (void *)1);
    os_tab(tabs, "Keys", false, tab_cb, (void *)2);
    os_tab_count(frames, 3);
}

static void ex_filter(lv_obj_t *page)
{
    lv_obj_t *row = os_chips(page);
    os_chip_filter(row, "Weather", C_ACCENT, filter_cb, NULL);
    os_chip_sort(row, NULL, C_ACCENT, sort_cb, NULL);
}

static void ex_choice(lv_obj_t *page)
{
    (void)page;
    static const char *const KINDS[] = {"All", "Weather", "Tyres"};
    static const char *const SIGNALS[] = {"Any", "Good", "Weak"};
    static const int COUNTS[] = {12, 9, 3};
    const os_choice_group_t groups[] = {
        {.heading = "Kind", .names = KINDS, .counts = COUNTS, .count = 3, .chosen = 1},
        {.heading = "Signal", .names = SIGNALS, .count = 3},
    };
    os_choice_open(OS_CHOICE_FILTER, groups, 2, C_ACCENT, NULL, NULL, NULL);
}

static void ex_filter_empty(lv_obj_t *page)
{
    lv_obj_t *empty = os_empty(page, "No sensor passes the filter", NULL);
    os_chip_filter_clear(empty, C_ACCENT, clear_cb, NULL);
}

/* ---- Content ---- */

static void ex_item(lv_obj_t *page)
{
    static const struct {
        const char *name, *note;
        float dbm;
    } SENSORS[] = {
        {"Garden sensor", "21.4 °C · 5 min ago", -62},
        {"Front left tyre", "2.3 bar · 12 min ago", -78},
        {"Cellar", "14.0 °C · 1 h ago", -109},
    };
    for (int i = 0; i < 3; i++) {
        lv_obj_t *row = os_item(page, &(os_item_t){.icon = AETHER_SYM_LEVEL,
                                          .tint = C_ACCENT,
                                          .title = SENSORS[i].name,
                                          .note = SENSORS[i].note,
                                          .clicked = open_cb,
                                          .user_data = (void *)(intptr_t)i});
        os_signal_set(os_signal_create(os_item_side(row)), OS_SIGNAL_OOK, SENSORS[i].dbm);
        os_item_arrow(row);
    }
}

static void ex_item_chosen(lv_obj_t *page)
{
    os_item(page, &(os_item_t){.title = "Kitchen", .note = "In use", .chosen = true, .clicked = open_cb});
    lv_obj_t *row = os_item(page, &(os_item_t){.title = "Bedroom", .note = "Not connected", .clicked = open_cb});
    os_item_more(row, "Last seen 3 days ago");
}

static void ex_card(lv_obj_t *page)
{
    lv_obj_t *card = os_card(page);
    os_label(card, "Garden sensor", &aether_font_32, OS_C_TEXT);
    os_pair(card, "Temperature", "21.4 °C", OS_C_TEXT);
    os_pair(card, "Battery", "Low", OS_C_WARN);
    os_pair(card, "Identifier", "0x3A71", OS_C_TEXT);
}

static void ex_label(lv_obj_t *page)
{
    os_label(page, "21.4 °C", &aether_display_48, OS_C_TEXT);
    os_label(page, "Garden sensor", &aether_font_32, OS_C_TEXT);
    os_label(page, "What a person reads", &aether_font_26, OS_C_TEXT);
    os_label(page, "What goes with it", &aether_font_20, OS_C_DIM);
}

static void ex_label_wrap(lv_obj_t *page)
{
    os_label_wrap(page, "Most sensors send once a minute. Leave the screen open.", &aether_font_26, OS_C_TEXT);
}

static void ex_signal(lv_obj_t *page)
{
    static const float DBM[] = {-52, -66, -74, -91};
    lv_obj_t *row = os_row(page, 24);
    for (int i = 0; i < 4; i++) {
        os_signal_set(os_signal_create(row), OS_SIGNAL_WIFI, DBM[i]);
    }
    os_signal_set_none(os_signal_create(row));
}

static void ex_figures(lv_obj_t *page)
{
    char text[32];
    lv_obj_t *card = os_card(page);
    os_fmt_mhz(text, sizeof text, 869525000, 3, 4);
    os_pair(card, "Frequency", text, OS_C_TEXT);
    os_fmt_ago(text, sizeof text, 300);
    os_pair(card, "Last heard", text, OS_C_TEXT);
    os_fmt_distance(text, sizeof text, 2340);
    os_pair(card, "Distance", text, OS_C_TEXT);
    os_fmt_bytes(text, sizeof text, 1468006);
    os_pair(card, "Size", text, OS_C_TEXT);
}

static void ex_layout(lv_obj_t *page)
{
    lv_obj_t *column = os_column(page, OS_TOUCH_GAP);
    for (int i = 0; i < 2; i++) {
        lv_obj_t *row = os_row(column, OS_TOUCH_GAP);
        for (int k = 0; k < 3; k++) {
            lv_obj_t *box = os_box_fill(row, OS_C_CARD, 16);
            lv_obj_set_height(box, OS_ROW_MIN);
            lv_obj_set_flex_grow(box, 1);
        }
    }
}

/* ---- Input ---- */

static void ex_field(lv_obj_t *page)
{
    os_field(page, "Name", OS_FIELD_NAME, "Garden sensor", 24, C_ACCENT);
    lv_obj_t *frequency = os_field(page, "Frequency", OS_FIELD_NUMBER, "868.3", 7, C_ACCENT);
    os_field_unit(frequency, "MHz");
}

static void ex_field_error(lv_obj_t *page)
{
    lv_obj_t *port = os_field(page, "Port", OS_FIELD_NUMBER, "99999", 5, C_ACCENT);
    os_field_error(port, "Between 1 and 65535");
}

static void ex_field_secret(lv_obj_t *page)
{
    os_field(page, "Password", OS_FIELD_SECRET, "correct horse", 64, C_ACCENT);
}

static void ex_search(lv_obj_t *page)
{
    os_search(page, "Search sensors", "garden", 24, C_ACCENT, search_cb, NULL);
}

static void ex_dropdown(lv_obj_t *page)
{
    os_dropdown(page, "Every minute\nEvery 5 minutes\nEvery hour", 1, period_cb, NULL);
}

static void ex_slider(lv_obj_t *page)
{
    os_label(page, "Threshold", &aether_font_26, OS_C_TEXT);
    os_slider(page, 0, 100, 60, C_ACCENT, level_cb, NULL);
}

/* ---- Feedback ---- */

static void ex_loading(lv_obj_t *page)
{
    lv_obj_t *wait = os_loading_row(page, "Downloading", "", C_ACCENT);
    os_loading_update(wait, 41, NULL, "1.2 of 4.8 MB · 350 kB/s · 10 s left");
}

static void ex_loading_page(lv_obj_t *page)
{
    os_loading_page(page, "Listening", "The first one takes up to a minute", C_ACCENT);
}

static void ex_empty(lv_obj_t *page)
{
    os_empty(page, "No sensors yet", "Most of them send once a minute. Leave the screen open.");
}

static void ex_empty_retry(lv_obj_t *page)
{
    lv_obj_t *empty = os_empty(page, "Could not read this folder", NULL);
    os_chip_retry(empty, C_ACCENT, retry_cb, NULL);
}

static void ex_notice(lv_obj_t *page)
{
    os_notice(page, OS_NOTICE_INFO, "Sensors send every minute or so.");
    os_notice(page, OS_NOTICE_GOOD, "Saved on the card.");
    os_notice(page, OS_NOTICE_WARN, "The battery of this sensor is low.");
    os_notice(page, OS_NOTICE_BAD, "The card refused the file.");
}

static void ex_copy(lv_obj_t *page)
{
    lv_obj_t *card = os_card(page);
    lv_obj_t *id = os_label(card, "0x3A71", &aether_font_32, OS_C_TEXT);
    os_copy_on_hold(id);
    os_copy("0x3A71");
}

/* ---- Over the screen ---- */

static void ex_confirm(lv_obj_t *page)
{
    (void)page;
    os_confirm(&(os_confirm_t){.question = "Delete this sensor?",
        .name = "Garden sensor",
        .detail = "Its readings go with it.",
        .yes = delete_yes});
}

static void ex_modal_sheet(lv_obj_t *page)
{
    (void)page;
    lv_obj_t *sheet = os_modal_open(OS_MODAL_SHEET);
    os_label(sheet, "Export", &aether_font_32, OS_C_TEXT);
    os_button(sheet, "As a table", export_cb, NULL);
    os_button(sheet, "As text", export_cb, NULL);
}

static void ex_modal_centre(lv_obj_t *page)
{
    (void)page;
    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
    os_label(card, "New group", &aether_font_32, OS_C_TEXT);
    os_field(card, "Name", OS_FIELD_NAME, "", 24, C_ACCENT);
    lv_obj_t *row = os_buttons(card);
    os_button(row, os_word(OS_W_CANCEL), close_cb, NULL);
    os_button_main(row, os_word(OS_W_SAVE), C_ACCENT, save_cb, NULL);
}

/* A page is as tall as what it holds, or `tall` for what is centred in one; what
 * opens over the screen is cut out of it. */
#define EX_SCREEN (-1)
static const struct {
    const char *name;
    void (*draw)(lv_obj_t *page);
    int32_t tall;
} EXAMPLES[] = {
#define X(name, tall) {#name, ex_##name, tall}
    X(button, 0),
    X(button_row, 0),
    X(button_symbol, 0),
    X(button_disabled, 0),
    X(button_icon, 0),
    X(button_icon_small, 0),
    X(switch, 0),
    X(chips, 0),
    X(chips_more, 0),
    X(tabs, 0),
    X(filter, 0),
    X(choice, EX_SCREEN),
    X(filter_empty, 360),
    X(item, 0),
    X(item_chosen, 0),
    X(card, 0),
    X(label, 0),
    X(label_wrap, 0),
    X(signal, 0),
    X(figures, 0),
    X(layout, 0),
    X(field, 0),
    X(field_error, 0),
    X(field_secret, 0),
    X(search, 0),
    X(dropdown, 0),
    X(slider, 0),
    X(loading, 0),
    X(loading_page, 380),
    X(empty, 380),
    X(empty_retry, 360),
    X(notice, 0),
    X(confirm, EX_SCREEN),
    X(modal_sheet, EX_SCREEN),
    X(modal_centre, EX_SCREEN),
    X(copy, EX_SCREEN), /* last: its message stays for a moment */
#undef X
};

static void examples_run(int frames)
{
    for (int f = 0; f < frames; f++) {
        sim_tick();
        usleep(1000);
    }
}

/* Draws each one alone on a covered screen, and prints where in the picture it
 * is, for shoot-examples.sh to cut. AETHER_EXAMPLES=<k>/<n> draws one part in
 * n of them, so that n simulators share the work. */
static int shoot_examples(const char *dir)
{
    const char *share = getenv("AETHER_EXAMPLES");
    int part = 0, parts = 1;
    if (share && (sscanf(share, "%d/%d", &part, &parts) != 2 || parts < 1)) {
        printf("E examples: AETHER_EXAMPLES is <k>/<n>\n");
        return 1;
    }
    os_lock_unlock();
    examples_run(200);
    for (size_t i = 0; i < sizeof EXAMPLES / sizeof *EXAMPLES; i++) {
        if ((int)i % parts != part) {
            continue;
        }
        lv_obj_t *cover = os_box_fill(lv_screen_active(), OS_C_BG, 0);
        lv_obj_set_size(cover, lv_pct(100), lv_pct(100));
        lv_obj_set_style_text_font(cover, &aether_font_26, LV_PART_MAIN);
        lv_obj_t *page = os_column(cover, EXAMPLES[i].draw == ex_item || EXAMPLES[i].draw == ex_item_chosen
                                              ? 0 : OS_TOUCH_GAP);
        lv_obj_set_style_pad_all(page, OS_MARGIN, LV_PART_MAIN);
        if (EXAMPLES[i].tall > 0) {
            lv_obj_set_height(page, EXAMPLES[i].tall);
        }
        EXAMPLES[i].draw(page);
        examples_run(450);
        char path[512];
        snprintf(path, sizeof path, "%s/%s.bmp", dir, EXAMPLES[i].name);
        os_ui_sim_screenshot(path);
        lv_area_t a;
        lv_obj_get_coords(page, &a);
        const bool screen = EXAMPLES[i].tall == EX_SCREEN;
        printf("EXAMPLE %s %d %d\n", EXAMPLES[i].name, screen ? 0 : (int)a.y1, screen ? 0 : (int)a.y2 + 1);
        os_modal_close();
        lv_obj_delete(cover);
        examples_run(60);
    }
    return 0;
}
