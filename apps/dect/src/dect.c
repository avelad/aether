/*
 * DECT Scanner — the cordless telephones' bases around, by what they send
 * (docs/apps/DECT.md). An external app: built from apps/dect/ and loaded from
 * the microSD (docs/apps/EXTERNAL-APPS.md).
 *
 * dc_air.c receives on a task of its own; this file only draws the state it
 * copies out. A screen is laid out again when what it shows changes; the
 * figures that move are set in place.
 */
#include <stdio.h>
#include <string.h>

#include "aether/app.h"
#include "aether_font.h"
#include "dc_air.h"
#include "dc_book.h"
#include "esp_timer.h"
#include "lvgl.h"
#include "os_chips.h"
#include "os_empty.h"
#include "os_i18n.h"
#include "os_input.h"
#include "os_metrics.h"
#include "os_palette.h"
#include "os_power.h"
#include "os_rf.h"
#include "os_time.h"
#include "os_fmt.h"
#include "os_label.h"
#include "os_loading.h"
#include "os_signal.h"

#include "dect_i18n_T.inc"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}

#define C_ACCENT 0x5dcaa5
#define C_BAR    0x1d9e75

#define PAD       24
#define SCROLL_W  16 /* kept at the right for the scroll bar */
#define GRAPH_H   (s_wide ? 168 : 200)
#define CHART_H   280
#define BRIDGE    4 /* seconds missing that the line goes over */
#define RUNS      (DC_HISTORY / (BRIDGE + 2) + 1)
#define NOW_S     15 /* heard this lately, it is here */
#define SAVE_US   20000000
#define TREND     3   /* seconds on each side of a comparison */
#define TREND_DB  2.0f

typedef enum {
    V_LIST,
    V_BASE,
    V_NAME,
    V_INFO,
    V_CHANNELS
} view_t;
typedef enum {
    ONLY_ALL,
    ONLY_NEW,
    ONLY_BUSINESS
} only_t;

static lv_obj_t *s_root;
static lv_timer_t *s_tick;
static dc_state_t s;
static int64_t s_now; /* the bases' clock when last drawn */
static uint32_t s_signature;
static bool s_pending, s_wide;
static view_t s_view;
static bool s_from_channels; /* the base was opened there */
static only_t s_only;
static uint64_t s_open;      /* the base on screen */
static int s_channel = -1;   /* the one chosen; -1: the strongest */
static int64_t s_saved_us;
static lv_obj_t *s_field;    /* the name's, while its page is open */

/* What moves, set again every half second. */
typedef enum {
    F_SEEN,
    F_LEVEL,
    F_CHANNEL,
    F_CHANNEL_MHZ,
    F_LAST,
    F_TREND
} figure_t;
static struct {
    lv_obj_t *label;
    figure_t what;
    uint64_t rfpi;
} s_live[2 * DC_BASES + 16];
static int s_live_count;
static struct {
    lv_obj_t *signal;
    uint64_t rfpi;
} s_bar[DC_BASES];
static int s_bars;
static lv_obj_t *s_run[RUNS];
static lv_point_precise_t s_points[2 * DC_HISTORY];
static int s_graph_w;
static lv_obj_t *s_column[DC_CARRIERS], *s_digit[DC_CARRIERS];

/* ------------------------------------------------------------------ figures */

static const dc_base_t *base(uint64_t rfpi)
{
    return dc_find(&s.track, rfpi);
}
static int age(const dc_base_t *b)
{
    const int64_t d = (s_now - b->last) / DC_TICKS;
    return d < 0 ? 0 : (int)d;
}
static bool here(const dc_base_t *b)
{
    return age(b) < NOW_S;
}
static bool is_new(uint64_t rfpi)
{
    const dc_known_t *k = dc_book_find(rfpi);
    return !k || !k->old;
}
static bool wanted(const dc_base_t *b)
{
    return dc_shown(b) && (s_only != ONLY_NEW || is_new(b->rfpi)) &&
           (s_only != ONLY_BUSINESS || dc_class(b->rfpi) == DC_BUSINESS);
}
/* The bases that are shown, in the order they were first heard, so that rows
 * do not jump about. */
static int in_order(uint8_t *order, bool all)
{
    int n = 0;
    for (int i = 0; i < DC_BASES; i++) {
        const dc_base_t *b = &s.track.base[i];
        if (!(all ? dc_shown(b) : wanted(b))) {
            continue;
        }
        int k = n++;
        for (; k > 0 && s.track.base[order[k - 1]].first > b->first; k--) {
            order[k] = order[k - 1];
        }
        order[k] = (uint8_t)i;
    }
    return n;
}

static void fmt_rfpi(uint64_t rfpi, char *out, size_t cap)
{
    snprintf(out, cap, "%02X%08lX", (unsigned)(rfpi >> 32 & 0xff), (unsigned long)(rfpi & 0xffffffffu));
}
static void fmt_name(uint64_t rfpi, char *out, size_t cap)
{
    const dc_known_t *k = dc_book_find(rfpi);
    if (k && k->name[0]) {
        snprintf(out, cap, "%s", k->name);
    } else {
        snprintf(out, cap, T(T_BASE_N), (unsigned)(rfpi & 0xffff));
    }
}
static void fmt_type(uint64_t rfpi, char *out, size_t cap)
{
    static const int KIND[] = {T_HOME, T_BUSINESS, T_PUBLIC, T_OTHER};
    const dc_class_t c = dc_class(rfpi);
    const int n = dc_antenna(rfpi);
    if (c == DC_HOME && !n) {
        snprintf(out, cap, "%s", T(KIND[c]));
    } else {
        snprintf(out, cap, T(T_TYPE_ANTENNA), T(KIND[c]), n);
    }
}
/* The mean of some of the last seconds; DC_QUIET: nothing was heard in them. */
static float mean(const dc_base_t *b, int back, int n)
{
    float sum = 0;
    int k = 0;
    for (int i = back; i < back + n; i++) {
        const float v = dc_past(b, s_now, i);
        if (v > DC_QUIET) {
            sum += v;
            k++;
        }
    }
    return k ? sum / (float)k : DC_QUIET;
}
/* Which way the signal goes: up or down, not how far the base is. */
static int trend(const dc_base_t *b)
{
    const float now = mean(b, 0, TREND);
    const float before = mean(b, TREND, TREND);
    if (now <= DC_QUIET || before <= DC_QUIET) {
        return T_NO_TREND;
    }
    if (now - before > TREND_DB) {
        return T_CLOSER;
    }
    return before - now > TREND_DB ? T_FARTHER : T_STEADY;
}
static void fmt_figure(figure_t what, const dc_base_t *b, char *out, size_t cap)
{
    char t[24];
    out[0] = '\0';
    if (!b) {
        return;
    }
    switch (what) {
    case F_SEEN:
        if (here(b) && is_new(b->rfpi)) {
            snprintf(out, cap, "%s", T(T_NEW));
            break;
        }
        os_fmt_ago(out, cap, age(b));
        break;
    case F_LAST:
        os_fmt_ago(out, cap, age(b));
        break;
    case F_LEVEL:
        if (here(b)) {
            os_fmt_percent(out, cap, dc_percent(b->level), 0);
        } else {
            snprintf(out, cap, "—");
        }
        break;
    case F_CHANNEL:
        snprintf(out, cap, T(T_CHANNEL_N), b->carrier);
        break;
    case F_CHANNEL_MHZ:
        os_fmt_mhz(t, sizeof t, dc_khz(b->carrier) * 1000, 3, 3);
        snprintf(out, cap, "%d · %s", b->carrier, t);
        break;
    case F_TREND:
        snprintf(out, cap, "%s", T(here(b) ? trend(b) : T_NOT_HEARD));
        break;
    }
}
static uint32_t colour_of(figure_t what, const dc_base_t *b)
{
    if (what == F_SEEN) {
        return b && here(b) && is_new(b->rfpi) ? C_ACCENT : OS_C_DIM;
    }
    if (what == F_TREND) {
        const int t = b && here(b) ? trend(b) : T_NOT_HEARD;
        if (t == T_CLOSER) {
            return C_ACCENT;
        }
        return t == T_FARTHER || t == T_NOT_HEARD ? OS_C_WARN : OS_C_DIM;
    }
    return what == F_CHANNEL ? OS_C_DIM : OS_C_TEXT;
}
/* The carriers of a mask: "0-9", "0, 2-5". */
static void fmt_carriers(uint16_t mask, char *out, size_t cap)
{
    size_t n = 0;
    out[0] = '\0';
    for (int c = 0; c < DC_CARRIERS && n < cap; c++) {
        if (!(mask >> c & 1)) {
            continue;
        }
        int to = c;
        while (to + 1 < DC_CARRIERS && mask >> (to + 1) & 1) {
            to++;
        }
        const char *comma = n ? ", " : "";
        if (to > c) {
            n += (size_t)snprintf(out + n, cap - n, "%s%d-%d", comma, c, to);
        } else {
            n += (size_t)snprintf(out + n, cap - n, "%s%d", comma, c);
        }
        c = to;
    }
}

/* ------------------------------------------------------------------ widgets */

static lv_obj_t *box(lv_obj_t *parent, uint32_t bg, int radius)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_style_bg_color(o, lv_color_hex(bg), LV_PART_MAIN);
    /* The ground is the shell's: it differs with the panel. */
    lv_obj_set_style_bg_opa(o, bg == OS_C_BG ? LV_OPA_TRANSP : LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(o, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(o, radius, LV_PART_MAIN);
    lv_obj_set_style_pad_all(o, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(o, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_clickable(o, false);
    return o;
}
static lv_obj_t *text(lv_obj_t *parent, const char *t, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), LV_PART_MAIN);
    lv_label_set_text(l, t);
    return l;
}
static lv_obj_t *wrap_text(lv_obj_t *parent, const char *t, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = text(parent, t, font, colour);
    lv_obj_set_width(l, lv_pct(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    return l;
}
/* What takes the room that the rest of a row leaves. */
static lv_obj_t *grow(lv_obj_t *o)
{
    lv_obj_set_width(o, 0);
    lv_obj_set_flex_grow(o, 1);
    return o;
}
static lv_obj_t *flex(lv_obj_t *parent, lv_flex_flow_t flow, int gap)
{
    lv_obj_t *o = box(parent, OS_C_BG, 0);
    lv_obj_set_width(o, lv_pct(100));
    lv_obj_set_height(o, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(o, flow);
    lv_obj_set_style_pad_row(o, gap, LV_PART_MAIN);
    lv_obj_set_style_pad_column(o, gap, LV_PART_MAIN);
    return o;
}
static lv_obj_t *line(lv_obj_t *parent, int gap)
{
    lv_obj_t *r = flex(parent, LV_FLEX_FLOW_ROW, gap);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return r;
}
static lv_obj_t *card(lv_obj_t *parent)
{
    lv_obj_t *c = box(parent, OS_C_CARD, 16);
    lv_obj_set_width(c, lv_pct(100));
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(c, PAD, LV_PART_MAIN);
    lv_obj_set_style_pad_row(c, 12, LV_PART_MAIN);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    return c;
}
/* A label that shows a figure and keeps up with it. */
static lv_obj_t *live(lv_obj_t *l, figure_t what, uint64_t rfpi)
{
    char t[96];
    const dc_base_t *b = base(rfpi);
    fmt_figure(what, b, t, sizeof t);
    lv_label_set_text(l, t);
    lv_obj_set_style_text_color(l, lv_color_hex(colour_of(what, b)), LV_PART_MAIN);
    if (s_live_count < (int)(sizeof s_live / sizeof s_live[0])) {
        s_live[s_live_count].label = l;
        s_live[s_live_count].what = what;
        s_live[s_live_count++].rfpi = rfpi;
    }
    return l;
}
static lv_obj_t *pair(lv_obj_t *parent, const char *k, const char *v)
{
    lv_obj_t *r = line(parent, 16);
    text(r, k, &aether_font_20, OS_C_DIM);
    lv_obj_t *l = grow(text(r, v, &aether_font_26, OS_C_TEXT));
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    return l;
}

typedef enum {
    A_LISTEN,
    A_WIFI,
    A_CHANNELS,
    A_NAME,
    A_INFO,
    A_SAVE,
    A_FILTER,
    A_CHANNEL, /* and its number */
    A_BASE = A_CHANNEL + DC_CARRIERS /* and the base's place in the track */
} action_t;
static void act_cb(lv_event_t *e);
static lv_obj_t *press(lv_obj_t *parent, uint32_t bg, int action)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(b, 16, LV_PART_MAIN);
    lv_obj_set_width(b, lv_pct(100));
    lv_obj_set_style_min_height(b, OS_ROW_MIN, LV_PART_MAIN);
    lv_obj_add_event_cb(b, act_cb, LV_EVENT_CLICKED, (void *)(intptr_t)action);
    return b;
}
static void button(lv_obj_t *row, int label, bool main, int action)
{
    lv_obj_t *b = grow(press(row, main ? C_ACCENT : OS_C_BTN, action));
    lv_obj_set_style_pad_hor(b, 8, LV_PART_MAIN);
    lv_obj_center(text(b, T(label), &aether_font_26, main ? OS_C_DARK : OS_C_TEXT));
}
/* What keeps it from listening is the Wi-Fi, which its button turns off. */
static bool wifi_on(void)
{
    return !s.listening && s.err == DC_WIFI_ON;
}
static int listen_label(void)
{
    if (s.listening) {
        return T_STOP;
    }
    return wifi_on() ? T_WIFI_TURN_OFF : T_LISTEN;
}
/* The buttons at a page's foot; with little height, among its contents. */
static void footer(lv_obj_t *row)
{
    if (s_view == V_BASE) {
        button(row, T_NAME, false, A_NAME);
        button(row, T_INFO, true, A_INFO);
        return;
    }
    const bool wifi = wifi_on();
    button(row, listen_label(), !s.listening, wifi ? A_WIFI : A_LISTEN);
    if (!wifi) {
        button(row, T_CHANNELS, false, A_CHANNELS);
    }
}
static int place_of(const dc_base_t *b)
{
    return (int)(b - s.track.base);
}

/* -------------------------------------------------------------------- list */

static const char *error_text(void)
{
    switch (s.err) {
    case DC_WIFI_ON:
        return T(T_WIFI_ON);
    case DC_NO_RADIO:
        return T(T_NO_RADIO);
    case DC_NO_MEMORY:
        return T(T_NO_MEMORY);
    default:
        return T(T_RADIO_FAILED);
    }
}
static void set_bar(int i)
{
    const dc_base_t *b = base(s_bar[i].rfpi);
    if (b && here(b)) {
        /* The radio gives no level in dBm: a share of what it can tell apart. */
        const int share = dc_percent(b->level);
        char t[16];
        os_fmt_percent(t, sizeof t, share, 0);
        os_signal_set_level(s_bar[i].signal, 1 + (share >= 25) + (share >= 50) + (share >= 75), t);
    } else {
        os_signal_set_none(s_bar[i].signal);
    }
}
static void base_row(lv_obj_t *list, const dc_base_t *b)
{
    char t[64];
    const bool now = here(b);
    lv_obj_t *c = press(list, OS_C_CARD, A_BASE + place_of(b));
    if (s_wide) {
        lv_obj_set_width(c, lv_pct(49));
    }
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(c, 20, LV_PART_MAIN);
    lv_obj_set_style_pad_row(c, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_column(c, 16, LV_PART_MAIN);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *mid = grow(box(c, OS_C_CARD, 0));
    lv_obj_set_height(mid, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(mid, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_pad_row(mid, 6, LV_PART_MAIN);
    lv_obj_set_flex_flow(mid, LV_FLEX_FLOW_COLUMN);
    lv_obj_t *r = line(mid, 16);
    fmt_name(b->rfpi, t, sizeof t);
    os_label_scroll(grow(text(r, t, &aether_font_26, now ? OS_C_TEXT : OS_C_DIM)));
    live(text(r, "", &aether_font_20, OS_C_DIM), F_SEEN, b->rfpi);
    r = line(mid, 16);
    fmt_type(b->rfpi, t, sizeof t);
    grow(text(r, t, &aether_font_20, OS_C_DIM));
    live(text(r, "", &aether_font_20, OS_C_DIM), F_CHANNEL, b->rfpi);
    fmt_rfpi(b->rfpi, t, sizeof t);
    text(mid, t, &aether_font_20, OS_C_DIM);
    s_bar[s_bars].signal = os_signal_create(c);
    s_bar[s_bars].rfpi = b->rfpi;
    set_bar(s_bars++);
}
static void chip(lv_obj_t *row, int label, int action)
{
    os_chip(row, T(label), false, C_ACCENT, act_cb, (void *)(intptr_t)action);
}
/* All of them, the ones not seen before and the offices' ones. */
static const int ONLY_T[] = {T_ALL, T_ONLY_NEW, T_BUSINESS};
static void request_render(void);
static void filter_cb(int group, int index, void *user_data)
{
    (void)group;
    (void)user_data;
    s_only = (only_t)index;
    request_render();
}
static void filter_open(void)
{
    const char *names[] = {T(ONLY_T[0]), T(ONLY_T[1]), T(ONLY_T[2])};
    int counts[3] = {0};
    for (int i = 0; i < DC_BASES; i++) {
        const dc_base_t *b = &s.track.base[i];
        if (dc_shown(b)) {
            counts[ONLY_ALL]++;
            counts[ONLY_NEW] += is_new(b->rfpi);
            counts[ONLY_BUSINESS] += dc_class(b->rfpi) == DC_BUSINESS;
        }
    }
    const os_choice_group_t g = {.names = names, .counts = counts, .count = 3, .chosen = (int)s_only};
    os_choice_open(OS_CHOICE_FILTER, &g, 1, C_ACCENT, NULL, filter_cb, NULL);
}
static void build_list(lv_obj_t *list)
{
    uint8_t order[DC_BASES];
    char t[64];
    const int all = in_order(order, true);
    const int n = in_order(order, false);
    lv_obj_t *head = line(list, 16);
    if (all) {
        snprintf(t, sizeof t, T(n == 1 ? T_ONE_BASE : T_BASES), n);
    } else {
        snprintf(t, sizeof t, "%s", T(T_TITLE));
    }
    grow(text(head, t, &aether_font_32, OS_C_TEXT));
    text(head, T(s.listening ? T_LISTENING : T_PAUSED), &aether_font_20, s.listening ? C_ACCENT : OS_C_DIM);
    if (!s.listening && s.err != DC_OK) {
        wrap_text(card(list), error_text(), &aether_font_26, OS_C_WARN);
    }
    if (!all) {
        if (s.listening || s.err == DC_OK) {
            if (s.listening) {
                os_loading_page(list, T(T_SEARCHING), T(T_SEARCHING_SUB), C_ACCENT);
            } else {
                os_empty(list, T(T_PAUSED), T(T_SEARCHING_SUB));
            }
        }
        return;
    }
    lv_obj_t *chips = line(list, OS_CHIP_GAP);
    lv_obj_set_style_pad_ver(chips, 8, LV_PART_MAIN);
    os_chip_filter(
        chips, s_only == ONLY_ALL ? NULL : T(ONLY_T[s_only]), C_ACCENT, act_cb, (void *)(intptr_t)A_FILTER);
    if (s_wide) { /* height is what lacks: the page's buttons go here */
        grow(flex(chips, LV_FLEX_FLOW_ROW, 0));
        const bool wifi = wifi_on();
        chip(chips, listen_label(), wifi ? A_WIFI : A_LISTEN);
        chip(chips, T_CHANNELS, A_CHANNELS);
    }
    if (!n) {
        /* ui-ok(empty): the title says why, and the filter is above it */
        os_empty(list, T(s_only == ONLY_NEW ? T_NONE_NEW : T_NONE_BUSINESS), NULL);
    }
    lv_obj_t *o = list;
    if (s_wide) {
        o = flex(list, LV_FLEX_FLOW_ROW_WRAP, OS_TOUCH_GAP);
        lv_obj_set_flex_align(o, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    }
    for (int i = 0; i < n; i++) {
        base_row(o, &s.track.base[order[i]]);
    }
}

/* ----------------------------------------------------------------- one base */

/* The last minute: a line where one second followed another. */
static void graph_points(void)
{
    const dc_base_t *b = base(s_open);
    int run = 0;
    int from = 0;
    int n = 0;
    int last = -100;
    for (int i = 0; i < DC_HISTORY && b; i++) {
        const float v = dc_past(b, s_now, DC_HISTORY - 1 - i);
        if (v <= DC_QUIET) {
            continue;
        }
        if (n > from && i - last > BRIDGE + 1 && run < RUNS) {
            lv_line_set_points(s_run[run], s_points + from, (uint32_t)(n - from));
            lv_obj_set_hidden(s_run[run++], false);
            from = n;
        }
        const int x = 4 + i * (s_graph_w - 8) / (DC_HISTORY - 1);
        const int y = GRAPH_H - 6 - dc_percent(v) * (GRAPH_H - 12) / 100;
        if (n == from) { /* one alone is a dot */
            s_points[n].x = (lv_value_precise_t)(x - 4);
            s_points[n++].y = (lv_value_precise_t)y;
        }
        s_points[n].x = (lv_value_precise_t)x;
        s_points[n++].y = (lv_value_precise_t)y;
        last = i;
    }
    if (n > from && run < RUNS) {
        lv_line_set_points(s_run[run], s_points + from, (uint32_t)(n - from));
        lv_obj_set_hidden(s_run[run++], false);
    }
    for (; run < RUNS; run++) {
        lv_obj_set_hidden(s_run[run], true);
    }
}
static void signal_card(lv_obj_t *parent)
{
    lv_obj_t *c = card(parent);
    lv_obj_t *r = line(c, 16);
    grow(text(r, T(T_SIGNAL), &aether_font_20, OS_C_DIM));
    live(text(r, "", &aether_font_26, OS_C_DIM), F_TREND, s_open);
    live(text(c, "", &aether_display_64, OS_C_TEXT), F_LEVEL, s_open);
    lv_obj_update_layout(s_root);
    s_graph_w = lv_obj_get_width(c) - 2 * PAD;
    lv_obj_t *frame = box(c, OS_C_WELL, 8);
    lv_obj_set_size(frame, s_graph_w, GRAPH_H);
    for (int i = 1; i < 4; i++) {
        lv_obj_t *l = box(frame, OS_C_BTN, 0);
        lv_obj_set_size(l, s_graph_w, 1);
        lv_obj_set_pos(l, 0, GRAPH_H * i / 4);
    }
    for (int i = 0; i < RUNS; i++) {
        s_run[i] = lv_line_create(frame);
        lv_obj_set_style_line_width(s_run[i], 4, LV_PART_MAIN);
        lv_obj_set_style_line_color(s_run[i], lv_color_hex(C_BAR), LV_PART_MAIN);
    }
    graph_points();
    r = line(c, 16);
    grow(text(r, T(T_MINUTE_AGO), &aether_font_20, OS_C_DIM));
    text(r, T(T_NOW), &aether_font_20, OS_C_DIM);
}
/* Two columns side by side, or one under the other. */
static void columns(lv_obj_t *page, lv_obj_t **left, lv_obj_t **right)
{
    lv_obj_t *o = flex(page, s_wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN, OS_TOUCH_GAP);
    *left = flex(o, LV_FLEX_FLOW_COLUMN, OS_TOUCH_GAP);
    *right = flex(o, LV_FLEX_FLOW_COLUMN, OS_TOUCH_GAP);
    if (s_wide) {
        grow(*left);
        grow(*right);
    }
}
static void title(lv_obj_t *page)
{
    char t[64];
    fmt_name(s_open, t, sizeof t);
    wrap_text(page, t, &aether_font_32, OS_C_TEXT);
}
static void not_listening(lv_obj_t *page)
{
    if (!s.listening) {
        wrap_text(page, s.err == DC_OK ? T(T_PAUSED_SUB) : error_text(), &aether_font_20, OS_C_WARN);
    }
}
static void build_base(lv_obj_t *page)
{
    char t[64];
    lv_obj_t *left;
    lv_obj_t *right;
    title(page);
    not_listening(page);
    columns(page, &left, &right);
    signal_card(left);
    lv_obj_t *c = card(right);
    live(pair(c, T(T_CHANNEL), ""), F_CHANNEL_MHZ, s_open);
    const dc_known_t *k = dc_book_find(s_open);
    if (k && k->first) {
        os_time_stamp(k->first, t, sizeof t);
        pair(c, T(T_FIRST_SEEN), t);
    }
    live(pair(c, T(T_LAST_SEEN), ""), F_LAST, s_open);
    wrap_text(right, T(T_SIGNAL_SUB), &aether_font_20, OS_C_DIM);
    if (s_wide) {
        footer(line(right, OS_TOUCH_GAP));
    }
}
static void build_info(lv_obj_t *page)
{
    char t[64];
    lv_obj_t *left;
    lv_obj_t *right;
    const dc_base_t *b = base(s_open);
    const char *none = T(s.listening ? T_WAITING : T_UNKNOWN);
    const bool can = b && b->has_abilities;
    const bool sys = b && b->has_system;
    const uint32_t a = can ? b->abilities : 0;
    title(page);
    not_listening(page);
    columns(page, &left, &right);

    wrap_text(left, T(T_IDENTITY), &aether_font_20, OS_C_DIM);
    lv_obj_t *c = card(left);
    fmt_rfpi(s_open, t, sizeof t);
    pair(c, "RFPI", t);
    static const int KIND[] = {T_HOME, T_BUSINESS, T_PUBLIC, T_OTHER};
    pair(c, T(T_TYPE), T(KIND[dc_class(s_open)]));
    const int n = dc_antenna(s_open);
    snprintf(t, sizeof t, "%d", n);
    pair(c, T(T_ANTENNA), dc_class(s_open) == DC_HOME && !n ? T(T_ONLY_ONE) : t);

    wrap_text(left, T(T_RADIO), &aether_font_20, OS_C_DIM);
    c = card(left);
    if (sys) {
        fmt_carriers(b->carriers, t, sizeof t);
    }
    pair(c, T(T_CHANNELS_USED), sys ? t : none);
    snprintf(t, sizeof t, "%d", sys ? b->slot : 0);
    pair(c, T(T_SLOT), sys ? t : none);

    wrap_text(right, T(T_ANNOUNCES), &aether_font_20, OS_C_DIM);
    c = card(right);
    pair(c, T(T_GAP), can ? T(a & DC_CAN_GAP ? T_YES : T_NO) : none);
    pair(c, T(T_AUTH), can ? T(a & DC_MUST_AUTH ? T_REQUIRED : T_NOT_REQUIRED) : none);
    pair(c, T(T_CIPHER), can ? T(a & DC_CAN_CIPHER ? T_SUPPORTED : T_NOT_SUPPORTED) : none);
    pair(c, T(T_REGISTRATION), can ? T(a & DC_CAN_REGISTER ? T_OPEN : T_CLOSED) : none);
    wrap_text(right, T(T_ANNOUNCES_SUB), &aether_font_20, OS_C_DIM);
}

static void name_store(void)
{
    if (s_field) {
        dc_book_name(s_open, lv_textarea_get_text(s_field));
        dc_book_save();
    }
}
static void build_name(lv_obj_t *page)
{
    char t[24];
    const dc_known_t *k = dc_book_find(s_open);
    wrap_text(page, T(T_NAME), &aether_font_32, OS_C_TEXT);
    fmt_rfpi(s_open, t, sizeof t);
    wrap_text(page, t, &aether_font_20, OS_C_DIM);
    s_field = lv_textarea_create(page);
    lv_obj_set_width(s_field, lv_pct(100));
    lv_textarea_set_one_line(s_field, true);
    lv_textarea_set_max_length(s_field, (DC_NAME - 1) / 2); /* letters with an accent take two */
    lv_textarea_set_placeholder_text(s_field, T(T_NAME_HINT));
    lv_textarea_set_text(s_field, k ? k->name : "");
    lv_obj_set_style_text_font(s_field, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_height(s_field, OS_ROW_MIN);
    /* One line of aether_font_26 (32 px high), centred inside the border. */
    lv_obj_set_style_pad_ver(s_field, (OS_ROW_MIN - 32) / 2 - 6, LV_PART_MAIN);
    os_input_bind(s_field);
    os_input_set_autocap(s_field, true); /* after the bind: a name is prose */
    lv_obj_t *b = press(page, C_ACCENT, A_SAVE);
    lv_obj_center(text(b, T(T_SAVE), &aether_font_26, OS_C_DARK));
    lv_obj_add_event_cb(s_field, act_cb, LV_EVENT_READY, (void *)(intptr_t)A_SAVE);
}

/* ----------------------------------------------------------------- channels */

static int strongest(void)
{
    int most = 0;
    for (int c = 1; c < DC_CARRIERS; c++) {
        most = dc_minute(&s.track, s_now, c) > dc_minute(&s.track, s_now, most) ? c : most;
    }
    return most;
}
static void set_columns(void)
{
    for (int c = 0; c < DC_CARRIERS; c++) {
        const bool on = c == s_channel;
        const float v = dc_minute(&s.track, s_now, c);
        const int h = v > DC_QUIET ? dc_percent(v) * (CHART_H - 40) / 100 : 0;
        lv_obj_set_height(s_column[c], LV_MAX(h, 4));
        lv_obj_set_style_bg_color(s_column[c], lv_color_hex(on ? C_ACCENT : C_BAR), LV_PART_MAIN);
        lv_obj_set_style_text_color(s_digit[c], lv_color_hex(on ? C_ACCENT : OS_C_DIM), LV_PART_MAIN);
    }
}
static bool on_channel(const dc_base_t *b, int c)
{
    return dc_shown(b) && b->carrier == c && age(b) < DC_HISTORY;
}
static void step(lv_obj_t *row, const char *sign, int to)
{
    lv_obj_t *b = press(row, OS_C_BTN, A_CHANNEL + to);
    lv_obj_set_size(b, OS_ROW_MIN, OS_ROW_MIN);
    lv_obj_center(text(b, sign, &aether_font_26, OS_C_TEXT));
}
static void build_channels(lv_obj_t *page)
{
    char t[32];
    lv_obj_t *left;
    lv_obj_t *right;
    if (s_channel < 0) {
        s_channel = strongest();
    }
    lv_obj_t *r = line(page, 16);
    grow(text(r, T(T_CHANNELS), &aether_font_32, OS_C_TEXT));
    text(r, T(T_LAST_MINUTE), &aether_font_20, OS_C_DIM);
    not_listening(page);
    columns(page, &left, &right);
    lv_obj_t *c = card(left);
    lv_obj_t *chart = flex(c, LV_FLEX_FLOW_ROW, 0);
    lv_obj_set_height(chart, CHART_H);
    for (int i = DC_CARRIERS - 1; i >= 0; i--) {
        lv_obj_t *o = grow(flex(chart, LV_FLEX_FLOW_COLUMN, 8));
        lv_obj_set_height(o, lv_pct(100));
        lv_obj_set_clickable(o, true);
        lv_obj_add_event_cb(o, act_cb, LV_EVENT_CLICKED, (void *)(intptr_t)(A_CHANNEL + i));
        lv_obj_set_flex_align(o, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        s_column[i] = box(o, C_BAR, 4);
        lv_obj_set_width(s_column[i], lv_pct(64));
        snprintf(t, sizeof t, "%d", i);
        s_digit[i] = text(o, t, &aether_font_20, OS_C_DIM);
    }
    set_columns();
    wrap_text(c, "1880 - 1900 MHz", &aether_font_20, OS_C_DIM);

    c = card(right);
    char n[24];
    snprintf(n, sizeof n, T(T_CHANNEL_N), s_channel);
    /* The columns are narrow for a finger: these go to the ones beside. */
    r = line(c, 16);
    step(r, LV_SYMBOL_LEFT, (s_channel + 1) % DC_CARRIERS);
    lv_obj_t *mid = grow(flex(r, LV_FLEX_FLOW_COLUMN, 4));
    lv_obj_set_style_text_align(mid, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    wrap_text(mid, n, &aether_font_26, OS_C_TEXT);
    os_fmt_mhz(t, sizeof t, dc_khz(s_channel) * 1000, 3, 3);
    wrap_text(mid, t, &aether_font_20, OS_C_DIM);
    step(r, LV_SYMBOL_RIGHT, (s_channel + DC_CARRIERS - 1) % DC_CARRIERS);
    int found = 0;
    for (int i = 0; i < DC_BASES; i++) {
        const dc_base_t *b = &s.track.base[i];
        if (!on_channel(b, s_channel)) {
            continue;
        }
        char name[64];
        found++;
        lv_obj_t *row = press(c, OS_C_BTN, A_BASE + i);
        lv_obj_set_height(row, OS_ROW_MIN);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(row, 16, LV_PART_MAIN);
        fmt_name(b->rfpi, name, sizeof name);
        os_label_scroll(grow(text(row, name, &aether_font_26, OS_C_TEXT)));
        live(text(row, "", &aether_font_26, OS_C_TEXT), F_LEVEL, b->rfpi);
        text(row, LV_SYMBOL_RIGHT, &aether_font_26, OS_C_DIM);
    }
    if (!found) {
        wrap_text(c, T(T_NONE_ON_CHANNEL), &aether_font_20, OS_C_DIM);
    }
}

/* ------------------------------------------------------------------- render */

/* Everything the layout depends on: when it changes, it is built again. */
static uint32_t signature(void)
{
    uint32_t h = 2166136261u;
#define MIX(v) h = (h ^ (uint32_t)(v)) * 16777619u
    MIX(s.listening);
    MIX(s.err);
    MIX(s_view);
    MIX(s_only);
    if (s_view == V_LIST || s_view == V_CHANNELS) {
        for (int i = 0; i < DC_BASES; i++) {
            const dc_base_t *b = &s.track.base[i];
            if (dc_shown(b)) {
                MIX(b->rfpi);
                MIX(b->rfpi >> 32);
                MIX(s_view == V_LIST ? here(b) : on_channel(b, s_channel));
            }
        }
    }
    const dc_base_t *b = s_view == V_INFO ? base(s_open) : NULL;
    if (b) {
        MIX(b->has_abilities | b->has_system << 1 | b->abilities << 8);
        MIX(b->carriers | b->slot << 16);
    }
    return h;
#undef MIX
}

static void render(void)
{
    static view_t shown;
    static uint64_t shown_base;
    static lv_obj_t *scroll;
    static lv_obj_t *foot;
    s_pending = false;
    if (!s_root) {
        return;
    }
    lv_obj_update_layout(s_root);
    s_wide = lv_obj_get_width(s_root) > lv_obj_get_height(s_root);
    s_live_count = s_bars = 0;
    s_run[0] = s_column[0] = NULL;
    s_field = NULL;
    lv_obj_t *old = NULL;
    if (lv_obj_get_child_count(s_root) && shown == s_view && shown_base == s_open && s_view != V_NAME) {
        old = lv_obj_get_child(scroll, 0); /* built anew inside: it stays where it was */
        lv_obj_clean(foot);
    } else {
        lv_obj_set_scrollable(s_root, false);
        lv_obj_clean(s_root);
        lv_obj_t *page = flex(s_root, LV_FLEX_FLOW_COLUMN, 12);
        lv_obj_set_height(page, lv_pct(100));
        lv_obj_set_style_pad_left(page, 32, LV_PART_MAIN);
        lv_obj_set_style_pad_right(page, 32 - SCROLL_W, LV_PART_MAIN);
        lv_obj_set_style_pad_top(page, 8, LV_PART_MAIN);
        lv_obj_set_style_pad_bottom(page, 20, LV_PART_MAIN);
        scroll = flex(page, LV_FLEX_FLOW_COLUMN, 0);
        lv_obj_set_flex_grow(scroll, 1);
        lv_obj_set_clickable(scroll, true);
        lv_obj_set_scrollable(scroll, true);
        lv_obj_set_scroll_dir(scroll, LV_DIR_VER);
        foot = line(page, OS_TOUCH_GAP);
        lv_obj_set_style_pad_right(foot, SCROLL_W, LV_PART_MAIN);
        shown = s_view;
        shown_base = s_open;
    }
    lv_obj_t *body = flex(scroll, LV_FLEX_FLOW_COLUMN, OS_TOUCH_GAP);
    lv_obj_set_style_pad_right(body, SCROLL_W, LV_PART_MAIN);
    switch (s_view) {
    case V_BASE:
        build_base(body);
        break;
    case V_NAME:
        build_name(body);
        break;
    case V_INFO:
        build_info(body);
        break;
    case V_CHANNELS:
        build_channels(body);
        break;
    default:
        build_list(body);
        break;
    }
    if (old) {
        lv_obj_delete(old);
    }
    uint8_t order[DC_BASES];
    const bool below = (s_view == V_LIST && !(s_wide && in_order(order, true))) || (s_view == V_BASE && !s_wide);
    if (below) {
        footer(foot);
    }
    lv_obj_set_hidden(foot, !below);
    s_signature = signature();
}
static void render_async(void *arg)
{
    (void)arg;
    render();
}
static void request_render(void)
{
    if (!s_pending) {
        s_pending = true;
        lv_async_call(render_async, NULL);
    }
}

static void fetch(void)
{
    dc_air_copy(&s);
    s_now = dc_ticks(&s, esp_timer_get_time());
    for (int i = 0; i < DC_BASES; i++) {
        if (dc_shown(&s.track.base[i])) {
            dc_book_meet(s.track.base[i].rfpi, os_time_is_set() ? os_time_now() : 0);
        }
    }
}
static void tick_cb(lv_timer_t *t)
{
    (void)t;
    if (s_pending) {
        return;
    }
    fetch();
    if (esp_timer_get_time() - s_saved_us > SAVE_US) {
        s_saved_us = esp_timer_get_time();
        dc_book_save();
    }
    if (s_view == V_NAME) {
        return; /* a rebuild would take the field from under the keyboard */
    }
    if (signature() != s_signature) {
        request_render();
        return;
    }
    for (int i = 0; i < s_live_count; i++) {
        char v[96];
        const dc_base_t *b = base(s_live[i].rfpi);
        fmt_figure(s_live[i].what, b, v, sizeof v);
        lv_label_set_text(s_live[i].label, v);
        lv_obj_set_style_text_color(s_live[i].label, lv_color_hex(colour_of(s_live[i].what, b)), LV_PART_MAIN);
    }
    for (int i = 0; i < s_bars; i++) {
        set_bar(i);
    }
    if (s_run[0]) {
        graph_points();
    }
    if (s_column[0]) {
        set_columns();
    }
}

/* ---------------------------------------------------------------- lifecycle */

static void go(view_t v)
{
    s_view = v;
    dc_air_follow(v == V_LIST || v == V_CHANNELS ? 0 : s_open);
    request_render();
}
static void act_cb(lv_event_t *e)
{
    const int a = (int)(intptr_t)lv_event_get_user_data(e);
    switch (a) {
    case A_LISTEN:
        dc_air_listen(!s.listening);
        break;
    case A_WIFI:
        os_rf_wifi_off();
        dc_air_listen(true);
        break;
    case A_CHANNELS:
        s_channel = -1;
        go(V_CHANNELS);
        return;
    case A_NAME:
        go(V_NAME);
        return;
    case A_INFO:
        go(V_INFO);
        return;
    case A_SAVE:
        name_store();
        os_input_hide();
        go(V_BASE);
        return;
    case A_FILTER:
        filter_open();
        return;
    default:
        if (a >= A_CHANNEL && a < A_BASE) {
            s_channel = a - A_CHANNEL;
            request_render();
        } else if (a >= A_BASE && a < A_BASE + DC_BASES && s.track.base[a - A_BASE].rfpi) {
            s_open = s.track.base[a - A_BASE].rfpi;
            s_from_channels = s_view == V_CHANNELS;
            go(V_BASE);
        }
        return;
    }
    fetch();
    request_render();
}
static void on_resize(lv_event_t *e)
{
    (void)e;
    /* The keyboard opening shrinks the view: the field it types into stays. */
    if (s_view != V_NAME) {
        request_render();
    }
}
static void on_create(lv_obj_t *root)
{
    s_root = root;
    s_pending = false;
    s_view = V_LIST;
    s_only = ONLY_ALL;
    s_open = 0;
    s_channel = -1;
    s_saved_us = esp_timer_get_time();
    dc_book_open();
    os_power_wake_lock(); /* it listens for minutes with nobody touching it */
    dc_air_start();
    fetch();
    render();
    lv_obj_add_event_cb(root, on_resize, LV_EVENT_SIZE_CHANGED, NULL);
    s_tick = lv_timer_create(tick_cb, 500, NULL);
}
static void on_destroy(void)
{
    if (s_tick) {
        lv_timer_delete(s_tick);
        s_tick = NULL;
    }
    if (s_pending) {
        lv_async_call_cancel(render_async, NULL);
        s_pending = false;
    }
    dc_air_stop();
    dc_book_save();
    os_power_wake_unlock();
    s_root = s_field = NULL;
}
static bool on_back(void)
{
    switch (s_view) {
    case V_LIST:
        return false;
    case V_NAME:
        os_input_hide();
        go(V_BASE);
        break;
    case V_INFO:
        go(V_BASE);
        break;
    case V_BASE:
        go(s_from_channels ? V_CHANNELS : V_LIST);
        break;
    case V_CHANNELS:
        go(V_LIST);
        break;
    }
    return true;
}

/* Its name, icon and colour are in apps/dect/manifest.json. */
static const aether_app_t APP = {
    .api = AETHER_API,
    .on_create = on_create,
    .on_destroy = on_destroy,
    .on_back = on_back,
};
AETHER_APP(APP) // NOLINT(bugprone-casting-through-void): the SDK's entry macro; C has no reinterpret_cast
