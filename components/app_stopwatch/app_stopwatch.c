/*
 * Stopwatch — elapsed time and laps.
 *
 * Timing is esp_timer_get_time(): monotonic microseconds since boot. Never the
 * wall clock, which svc_net and svc_gnss both move without warning — a stopwatch
 * on wall time would jump, possibly backwards, mid-run.
 *
 * It does not count in the background: closing the app stops it. The value and
 * the lap list are file-scope statics, though, so they survive on_destroy and
 * reopening shows where it stopped rather than silently discarding four laps
 * because of a stray tap on Home.
 */
#include "aether_font.h"
#include "app_stopwatch.h"

#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "aether_icons.h"
#include "chrono.h"
#include "esp_timer.h"
#include "os_core.h"
#include "os_power.h"
#include "os_haptic.h"
#include "os_i18n.h"

/* --- i18n ------------------------------------------------------------- */

#include "app_stopwatch_i18n_T.inc"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}

static char dec_sep(void)
{
    return os_i18n_lang() == OS_LANG_EN ? '.' : ',';
}

/* --- state (survives on_destroy on purpose) --------------------------- */

static bool s_running;
static bool s_wake_held;   /* screen hold, only while it runs */
static int64_t s_start_us;        /* when the current run began */
static int64_t s_accum_us;        /* completed runs before it */
static int64_t *s_laps;            /* each lap's own duration, ms */
static int s_nlaps, s_cap;

static lv_obj_t *s_root, *s_primary, *s_lap_pane, *s_readout;
static lv_obj_t *s_display, *s_fraction, *s_state;
static lv_obj_t *s_list;
static lv_obj_t *s_left, *s_right;
static lv_obj_t *s_left_lbl, *s_right_lbl;
static lv_timer_t *s_tick;

static int64_t elapsed_ms(void)
{
    int64_t us = s_accum_us;
    if (s_running) {
        us += esp_timer_get_time() - s_start_us;
    }
    return us / 1000;
}

static int64_t laps_total_ms(void)
{
    int64_t t = 0;
    for (int i = 0; i < s_nlaps; i++) {
        t += s_laps[i];
    }
    return t;
}

static bool laps_push(int64_t ms)
{
    if (s_nlaps == s_cap) {
        /* No artificial cap: a lap is eight bytes, and capping a list that
         * already scrolls was settled against earlier in this project. */
        int cap = s_cap ? s_cap * 2 : 32;
        int64_t *p = realloc(s_laps, (size_t)cap * sizeof(int64_t));
        if (!p) {
            return false;
        }
        s_laps = p;
        s_cap = cap;
    }
    s_laps[s_nlaps++] = ms;
    return true;
}

/* --- rendering -------------------------------------------------------- */

static void refresh_buttons(void)
{
    if (!s_left_lbl || !s_right_lbl) {
        return;
    }

    const char *action;
    if (s_running) {
        action = T(T_STOP);
    } else if (elapsed_ms() > 0) {
        action = T(T_RESUME);
    } else {
        action = T(T_START);
    }
    lv_label_set_text(s_right_lbl, action);
    lv_obj_set_style_bg_color(s_right, lv_color_hex(s_running ? 0x3d1518 : 0x123a22), LV_PART_MAIN);
    lv_obj_set_style_text_color(s_right_lbl, lv_color_hex(s_running ? 0xf85149 : 0x3fb950), LV_PART_MAIN);

    lv_label_set_text(s_left_lbl, s_running ? T(T_LAP) : T(T_RESET));
    /* Nothing to reset and nothing to lap while idle at zero. */
    bool usable = s_running || elapsed_ms() > 0;
    lv_obj_set_style_opa(s_left, usable ? LV_OPA_COVER : LV_OPA_40, LV_PART_MAIN);
    if (usable) {
        lv_obj_remove_state(s_left, LV_STATE_DISABLED);
    } else {
        lv_obj_add_state(s_left, LV_STATE_DISABLED);
    }
    int state_id;
    if (s_running) {
        state_id = T_RUNNING;
    } else if (elapsed_ms() > 0) {
        state_id = T_PAUSED;
    } else {
        state_id = T_IDLE;
    }
    lv_label_set_text(s_state, T(state_id));
}

static const int32_t LAP_COLUMNS[] = {LV_GRID_FR(1), LV_GRID_FR(2), LV_GRID_FR(2), LV_GRID_TEMPLATE_LAST};
static const int32_t LAP_ROWS[] = {LV_GRID_CONTENT, LV_GRID_TEMPLATE_LAST};

static lv_obj_t *lap_row(lv_obj_t *parent, int height)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_set_size(row, LV_PCT(100), height);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_border_color(row, lv_color_hex(0x34434d), LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 1, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(row, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_column(row, 8, LV_PART_MAIN);
    lv_obj_set_grid_dsc_array(row, LAP_COLUMNS, LAP_ROWS);
    lv_obj_set_scrollable(row, false);
    lv_obj_set_clickable(row, false);
    return row;
}

static void lap_cell(lv_obj_t *row, int column, const char *text, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *label = lv_label_create(row);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, lv_color_hex(color), LV_PART_MAIN);
    lv_obj_set_grid_cell(
        label, column ? LV_GRID_ALIGN_END : LV_GRID_ALIGN_START, column, 1, LV_GRID_ALIGN_CENTER, 0, 1);
}

static void rebuild_laps(void)
{
    if (!s_list) {
        return;
    }
    lv_obj_clean(s_list);
    if (s_nlaps == 0) {
        lv_obj_t *empty = lv_label_create(s_list);
        lv_label_set_text(empty, T(T_EMPTY));
        lv_obj_set_width(empty, LV_PCT(100));
        lv_obj_set_style_text_color(empty, lv_color_hex(0xb0bec8), LV_PART_MAIN);
        lv_obj_set_style_pad_top(empty, 24, LV_PART_MAIN);
        return;
    }

    int best = -1;
    int worst = -1;
    chrono_lap_extremes(s_laps, s_nlaps, &best, &worst);

    int64_t split = laps_total_ms();
    for (int i = s_nlaps - 1; i >= 0; i--) {   /* newest first */
        lv_obj_t *row = lap_row(s_list, 88);

        uint32_t colour = 0xe6edf3;
        if (i == best) {
            colour = 0x3fb950;
        } else if (i == worst) {
            colour = 0xf85149;
        }

        char buf[24];
        snprintf(buf, sizeof(buf), "%d", i + 1);
        lap_cell(row, 0, buf, &aether_font_26, i == best || i == worst ? colour : 0xb0bec8);
        chrono_format(s_laps[i], buf, sizeof buf, dec_sep(), true);
        lap_cell(row, 1, buf, strlen(buf) > 8 ? &aether_font_20 : &aether_font_26, colour);

        chrono_format(split, buf, sizeof buf, dec_sep(), true);
        lap_cell(row, 2, buf, strlen(buf) > 8 ? &aether_font_20 : &aether_font_26, 0xb0bec8);

        split -= s_laps[i];
    }
}

/* Redraw at ~30 Hz rather than 100: the hundredths digit blurs either way, and
 * the value is read fresh from the clock so the rate cannot cause drift. */
static void tick_cb(lv_timer_t *t)
{
    (void)t;
    if (!s_display) {
        return;
    }
    char buf[24];
    chrono_format(elapsed_ms(), buf, sizeof buf, dec_sep(), true);
    char *fraction = strrchr(buf, dec_sep());
    if (!fraction) {
        return;
    }
    lv_label_set_text(s_fraction, fraction);
    *fraction = '\0';
    /* Hours add two fields; keep a long running value inside the small panel. */
    const lv_font_t *font;
    if (strlen(buf) > 8) {
        font = &aether_display_48;
    } else if (strlen(buf) > 5) {
        font = &aether_display_64;
    } else {
        font = &aether_digits_88;
    }
    lv_obj_set_style_text_font(s_display, font, LV_PART_MAIN);
    lv_label_set_text(s_display, buf);
}

/* --- actions ---------------------------------------------------------- */

static void toggle_cb(lv_event_t *ev)
{
    (void)ev;
    os_haptic_click();
    if (s_running) {
        s_accum_us += esp_timer_get_time() - s_start_us;
        s_running = false;
        if (s_wake_held) {
            os_power_wake_unlock();
            s_wake_held = false;
        }
    } else {
        s_start_us = esp_timer_get_time();
        s_running = true;
        /* A stopwatch you are watching must not go dark. A stopped one is just
         * a number on a screen and times out like any other. */
        if (!s_wake_held) {
            os_power_wake_lock();
            s_wake_held = true;
        }
    }
    refresh_buttons();
    tick_cb(NULL);
}

static void left_cb(lv_event_t *ev)
{
    (void)ev;
    if (s_running) {
        int64_t lap = elapsed_ms() - laps_total_ms();
        if (lap <= 0) {
            return;
        }
        os_haptic_tick();
        laps_push(lap);
        rebuild_laps();
        return;
    }
    if (elapsed_ms() == 0) {
        return;
    }
    os_haptic_click();
    s_accum_us = 0;
    s_nlaps = 0;
    rebuild_laps();
    refresh_buttons();
    tick_cb(NULL);
}

/* --- layout ----------------------------------------------------------- */

static lv_obj_t *action(lv_obj_t *parent, uint32_t bg, uint32_t fg, lv_event_cb_t cb, lv_obj_t **out_label)
{
    lv_obj_t *b = lv_button_create(parent);
    /* A PILL, NOT A CIRCLE, and the reason is the text.
     *
     * It was a 104 px circle with 16 px text in it, which the audit flagged as
     * reading like a caption in an empty disc. Growing the text to §7's `body`
     * then overflowed it: "Reiniciar" is 99 px at 26 px, in a content box of
     * 64 — and German's "Zurücksetzen" is longer still. A circle can only hold
     * a word that happens to be short in the language you are testing in.
     *
     * Share the available width and use §2's COMFORTABLE 112 for the height,
     * which these earn: starting and resetting a timer is the primary action on
     * the screen. The radius keeps the round end caps. */
    lv_obj_set_height(b, OS_TOUCH_COMFY);
    lv_obj_set_width(b, 0);
    lv_obj_set_flex_grow(b, 1);
    lv_obj_set_style_min_width(b, OS_TOUCH_COMFY, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(b, 16, LV_PART_MAIN);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *l = lv_label_create(b);
    lv_obj_set_style_text_font(l, &aether_font_26, LV_PART_MAIN);   /* §7: body */
    lv_obj_set_style_text_color(l, lv_color_hex(fg), LV_PART_MAIN);
    lv_obj_center(l);
    if (out_label) {
        *out_label = l;
    }
    return b;
}

static lv_obj_t *pane(lv_obj_t *parent)
{
    lv_obj_t *p = lv_obj_create(parent);
    lv_obj_set_style_bg_opa(p, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(p, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(p, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(p, 24, LV_PART_MAIN);
    lv_obj_set_flex_flow(p, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(p, false);
    lv_obj_set_clickable(p, false);
    return p;
}

static void reflow(lv_event_t *e)
{
    (void)e;
    if (!s_root || !s_primary) {
        return;
    }
    bool wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    /* Change geometry only: SIZE_CHANGED must never create or delete children. */
    lv_obj_set_flex_flow(s_root, wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_size(s_primary, wide ? LV_PCT(44) : LV_PCT(100), wide ? LV_PCT(100) : LV_SIZE_CONTENT);
    lv_obj_set_style_pad_top(s_primary, wide ? 0 : 48, LV_PART_MAIN);
    lv_obj_set_flex_align(s_primary, wide ? LV_FLEX_ALIGN_CENTER : LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
        LV_FLEX_ALIGN_CENTER);
    lv_obj_set_width(s_lap_pane, wide ? 0 : LV_PCT(100));
    lv_obj_set_height(s_lap_pane, wide ? LV_PCT(100) : 0);
    lv_obj_set_style_pad_left(s_lap_pane, wide ? 24 : 0, LV_PART_MAIN);
    lv_obj_set_style_border_side(s_lap_pane, LV_BORDER_SIDE_LEFT, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_lap_pane, wide ? 1 : 0, LV_PART_MAIN);
}

static void on_create(lv_obj_t *root)
{
    s_root = root;
    lv_obj_set_style_bg_color(root, lv_color_hex(0x0d1117), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(root, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(root, 32, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(root, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_gap(root, 24, LV_PART_MAIN);
    lv_obj_set_scrollable(root, false);

    s_primary = pane(root);
    lv_obj_t *title = lv_label_create(s_primary);
    lv_label_set_text(title, T(T_NAME));
    lv_obj_set_style_text_font(title, &aether_font_32, LV_PART_MAIN);
    s_state = lv_label_create(s_primary);
    lv_obj_set_style_text_font(s_state, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_state, lv_color_hex(0xb0bec8), LV_PART_MAIN);

    s_readout = pane(s_primary);
    lv_obj_set_size(s_readout, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_readout, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(s_readout, 0, LV_PART_MAIN);
    lv_obj_set_flex_align(s_readout, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    s_display = lv_label_create(s_readout);
    lv_obj_set_style_text_font(s_display, &aether_digits_88, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_display, lv_color_hex(0xffffff), LV_PART_MAIN);
    s_fraction = lv_label_create(s_readout);
    lv_obj_set_style_text_font(s_fraction, &aether_display_48, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_fraction, lv_color_hex(0xb0bec8), LV_PART_MAIN);

    lv_obj_t *row = pane(s_primary);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(row, 16, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(row, false);

    s_left = action(row, 0x21262d, 0xc9d1d9, left_cb, &s_left_lbl);
    s_right = action(row, 0x123a22, 0x3fb950, toggle_cb, &s_right_lbl);

    lv_obj_t *note = lv_label_create(s_primary);
    lv_label_set_text(note, T(T_LEAVES));
    lv_obj_set_width(note, LV_PCT(100));
    lv_obj_set_style_text_align(note, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_font(note, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(note, lv_color_hex(0xb0bec8), LV_PART_MAIN);

    s_lap_pane = pane(root);
    lv_obj_set_flex_grow(s_lap_pane, 1);
    lv_obj_set_style_pad_row(s_lap_pane, 0, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_lap_pane, lv_color_hex(0x34434d), LV_PART_MAIN);
    lv_obj_t *header = lap_row(s_lap_pane, 64);
    lap_cell(header, 0, T(T_LAPNO), &aether_font_20, 0xb0bec8);
    lap_cell(header, 1, T(T_PARTIAL), &aether_font_20, 0xb0bec8);
    lap_cell(header, 2, T(T_TOTAL), &aether_font_20, 0xb0bec8);
    s_list = lv_obj_create(s_lap_pane);
    lv_obj_set_width(s_list, LV_PCT(100));
    lv_obj_set_flex_grow(s_list, 1);
    lv_obj_set_style_bg_opa(s_list, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_list, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_list, 0, LV_PART_MAIN);
    os_corner_list_end(s_list, 0);
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_list, 0, LV_PART_MAIN);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);

    rebuild_laps();
    refresh_buttons();
    tick_cb(NULL);
    s_tick = lv_timer_create(tick_cb, 33, NULL);
    lv_obj_add_event_cb(root, reflow, LV_EVENT_SIZE_CHANGED, NULL);
    reflow(NULL);
}

static void on_destroy(void)
{
    /* A HOLD MUST NOT OUTLIVE THE SCREEN THAT TOOK IT. Leaving with it still
     * taken would leave the device unable to sleep at all, for the rest of the
     * boot, with nothing on screen explaining why. */
    if (s_wake_held) {
        os_power_wake_unlock();
        s_wake_held = false;
    }
    /* Decided: closing stops the count. The elapsed value and the laps stay in
     * their statics, so reopening resumes the reading rather than the run. */
    if (s_running) {
        s_accum_us += esp_timer_get_time() - s_start_us;
        s_running = false;
    }
    if (s_tick) {
        lv_timer_delete(s_tick);
        s_tick = NULL;
    }
    s_root = s_primary = s_lap_pane = s_readout = s_fraction = s_state = NULL;
    s_display = s_list = s_left = s_right = s_left_lbl = s_right_lbl = NULL;
}

static const char *name(void)
{
    return T(T_NAME);
}

static const os_app_t APP = {
    .id = "stopwatch",
    .name = name,
    .icon = AETHER_SYM_STOPWATCH,
    .color = 0x0e7490,
    .on_create = on_create,
    .on_destroy = on_destroy,
};

void app_stopwatch_register(void)
{
    os_app_register(&APP);
}
