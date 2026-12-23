/*
 * Drone Detector — the DJI drones around, by the DroneID frames they send
 * (docs/apps/DRONES.md). An external app: built from apps/drones/ and loaded
 * from the microSD (docs/apps/EXTERNAL-APPS.md).
 *
 * dr_air.c receives on a task of its own; this file only draws the state it
 * copies out. A screen is laid out again when what it shows changes; the
 * figures that move are set in place.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "aether/app.h"
#include "aether_font.h"
#include "dr_air.h"
#include "esp_timer.h"
#include "lvgl.h"
#include "os_i18n.h"
#include "os_metrics.h"
#include "os_power.h"
#include "os_rf.h"
#include "os_time.h"

#include "drones_i18n_T.inc"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}

#define C_CARD   0x161b22
#define C_BTN    0x26303b
#define C_LINE   0x3a4654
#define C_TEXT   0xe6edf3
#define C_DIM    0x9da7b3
#define C_ACCENT 0x3fb6e8
#define C_DARK   0x04141c
#define C_GOOD   0x31d35a
#define C_WARN   0xffb020
#define C_BLACK  0x000000

#define RING    248
#define DOTS    12
#define DOT     24
#define ICON    80
#define GRAPH_H 144
#define GRAPH_DB 40 /* its height: the strongest a drone was heard is 35 */
#define BRIDGE  2   /* values missing that the line goes over: a frame lost */
#define RUNS    (DR_HISTORY / (BRIDGE + 2) + 1)

static lv_obj_t *s_root;
static lv_timer_t *s_tick;
static dr_state_t s;
static int64_t s_now; /* the drones' clock when last drawn */
static uint32_t s_signature;
static bool s_pending, s_wide;
static uint32_t s_open; /* the drone whose detail is shown, 0: none */
static lv_obj_t *s_page, *s_foot;
static lv_obj_t *s_left, *s_right; /* what scrolls: the list, the detail */

/* ------------------------------------------------------------------ figures */

/* The labels that move, set again every half second. */
typedef enum {
    F_ELAPSED,
    F_RADIO_AGO,
    F_DB,
    F_LAST,
    F_FIRST,
    F_FRAMES,
    F_HEIGHT,
    F_STATE,
    F_SPEED,
    F_DRONE,
    F_PILOT,
    F_BETWEEN
} figure_t;
static struct {
    lv_obj_t *label;
    figure_t what;
    uint32_t id;
} s_live[DR_DRONES * 2 + 16];
static int s_live_count;
/* Each row's four signal bars, and the detail's graph. */
static struct {
    lv_obj_t *bar[4];
    uint32_t id;
} s_bars[DR_DRONES];
static int s_bars_count;
static lv_obj_t *s_dot[DOTS]; /* of the ring, while it is on screen */
static int s_lit;
static lv_obj_t *s_run[RUNS];
static lv_point_precise_t s_points[2 * DR_HISTORY];
static int s_graph_w;

static const dr_drone_t *drone(uint32_t id)
{
    for (int i = 0; i < DR_DRONES && id; i++) {
        if (s.track.drone[i].id == id) {
            return &s.track.drone[i];
        }
    }
    return NULL;
}
static int age(int64_t then)
{
    const int64_t d = (s_now - then) / DR_TICKS;
    return d < 0 ? 0 : (int)d;
}
static bool here(const dr_drone_t *d)
{
    return age(d->last) < DR_LOST_S;
}
static bool flying(const dr_drone_t *d)
{
    /* The newer drones' frames say something only once in the air. */
    return !d->empty && (d->msg.kind == DR_MSG_ENCRYPTED || (d->msg.kind == DR_MSG_OPEN && d->msg.in_air));
}

static uint32_t colour_of(const dr_drone_t *d)
{
    if (!here(d)) {
        return C_DIM;
    }
    return flying(d) ? C_GOOD : C_TEXT;
}

static void fmt_ago(int seconds, char *out, size_t cap)
{
    snprintf(out, cap, T(seconds < 60 ? T_AGO_S : T_AGO_MIN), seconds < 60 ? seconds : seconds / 60);
}
static void fmt_name(const dr_drone_t *d, char *out, size_t cap)
{
    const uint8_t *k = d->msg.session;
    const char *model = d->msg.kind == DR_MSG_OPEN ? dr_model(d->msg.product) : NULL;
    if (model) {
        snprintf(out, cap, "DJI %s", model);
    } else if (d->msg.kind == DR_MSG_ENCRYPTED) {
        snprintf(out, cap, "DJI · %02X%02X %02X%02X", k[0], k[1], k[2], k[3]);
    } else {
        snprintf(out, cap, "%s", T(T_UNNAMED));
    }
}
/* The time of day it was then; how long ago while the clock is not set. */
static void fmt_clock(int seconds, char *out, size_t cap)
{
    char t[48];
    if (!os_time_is_set()) {
        fmt_ago(seconds, out, cap);
        return;
    }
    os_time_stamp(os_time_now() - seconds, t, sizeof t);
    const char *p = strrchr(t, ':'); /* after the date, which is today's */
    while (p && p > t && p[-1] != ' ') {
        p--;
    }
    snprintf(out, cap, "%s", p ? p : t);
}
/* The generation of its radio, as far as its frames tell. */
static const char *radio(const dr_drone_t *d, bool brief)
{
    switch (d->radio) {
    case DR_RADIO_OPEN:
        switch (dr_drone_generation(d)) {
        case 2:
            return "O2";
        case 3:
            return "O3";
        default:
            return brief ? "O2/O3" : T(T_O2_O3);
        }
    case DR_RADIO_ENCRYPTED:
        return brief ? "O4/O4+" : T(d->msg.kind == DR_MSG_ENCRYPTED ? T_O4 : T_O4_LIKELY);
    default:
        return brief ? "" : T(T_NOT_KNOWN);
    }
}
static void fmt_state(const dr_drone_t *d, char *out, size_t cap)
{
    const bool open = d->msg.kind == DR_MSG_OPEN && !d->empty;
    if (!here(d)) {
        snprintf(out, cap, "%s", T(T_SEEN_BEFORE));
    } else if (!flying(d)) {
        const int unsaid = d->empty ? T_GROUND : T_STATE_UNKNOWN;
        snprintf(out, cap, "%s", T(open ? T_LANDED : unsaid));
    } else if (open && d->msg.has_height) {
        snprintf(out, cap, "%s · %d m", T(T_FLYING), (int)lrintf(d->msg.height_m));
    } else {
        snprintf(out, cap, "%s", T(T_FLYING));
    }
}
static void fmt_radio_ago(const dr_drone_t *d, char *out, size_t cap)
{
    char ago[32];
    const char *r = radio(d, true);
    fmt_ago(age(d->last), ago, sizeof ago);
    snprintf(out, cap, "%s%s%s%s%s", r, r[0] ? " · " : "",
        here(d) && d->msg.kind == DR_MSG_ENCRYPTED ? T(T_CIPHERED) : "",
        here(d) && d->msg.kind == DR_MSG_ENCRYPTED ? " · " : "", ago);
}
static void fmt_figure(figure_t what, const dr_drone_t *d, char *out, size_t cap)
{
    const int up = (int)((esp_timer_get_time() - s.since_us) / 1000000);
    char t[24];
    out[0] = '\0';
    if (what == F_ELAPSED) {
        snprintf(t, sizeof t, up < 3600 ? "%d:%02d" : "%d:%02d:%02d", up < 3600 ? up / 60 : up / 3600,
            up < 3600 ? up % 60 : up / 60 % 60, up % 60);
        snprintf(out, cap, T(T_SINCE), t);
        return;
    }
    if (!d) {
        return;
    }
    const dr_msg_t *m = &d->msg;
    switch (what) {
    case F_RADIO_AGO:
        fmt_radio_ago(d, out, cap);
        break;
    case F_DB:
        snprintf(out, cap, "%d dB", (int)lrintf(d->snr_db));
        break;
    case F_LAST:
        fmt_ago(age(d->last), out, cap);
        break;
    case F_FIRST:
        fmt_clock(age(d->first), out, cap);
        break;
    case F_FRAMES:
        snprintf(out, cap, "%lu", (unsigned long)d->frames);
        break;
    case F_STATE:
        fmt_state(d, out, cap);
        break;
    case F_HEIGHT:
        snprintf(out, cap, "%d m", (int)lrintf(m->height_m));
        break;
    case F_SPEED:
        snprintf(out, cap, "%d km/h", (int)lrintf(m->speed_ms * 3.6f));
        break;
    case F_DRONE:
        snprintf(out, cap, "%.5f, %.5f", m->lat, m->lon);
        break;
    case F_PILOT:
        snprintf(out, cap, "%.5f, %.5f", m->pilot_lat, m->pilot_lon);
        break;
    case F_BETWEEN: {
        const float far = dr_distance_m(m->lat, m->lon, m->pilot_lat, m->pilot_lon);
        if (far < 1000) {
            snprintf(out, cap, "%d m", (int)far);
        } else {
            snprintf(out, cap, "%d%c%d km", (int)far / 1000, os_i18n_lang() == OS_LANG_EN ? '.' : ',',
                (int)far / 100 % 10);
        }
        break;
    }
    default:
        break;
    }
}

/* ------------------------------------------------------------------ widgets */

static lv_obj_t *box(lv_obj_t *parent, uint32_t bg, int radius)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_style_bg_color(o, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_PART_MAIN);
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
static lv_obj_t *flex(lv_obj_t *parent, lv_flex_flow_t flow, int gap)
{
    lv_obj_t *o = box(parent, C_BLACK, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_width(o, lv_pct(100));
    lv_obj_set_height(o, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(o, flow);
    lv_obj_set_style_pad_row(o, gap, LV_PART_MAIN);
    lv_obj_set_style_pad_column(o, gap, LV_PART_MAIN);
    return o;
}
static lv_obj_t *middle(lv_obj_t *row)
{
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return row;
}
static lv_obj_t *grow_column(lv_obj_t *row)
{
    lv_obj_t *o = flex(row, LV_FLEX_FLOW_COLUMN, 4);
    lv_obj_set_width(o, 0);
    lv_obj_set_flex_grow(o, 1);
    return o;
}
static lv_obj_t *card(lv_obj_t *parent)
{
    lv_obj_t *c = box(parent, C_CARD, 16);
    lv_obj_set_width(c, lv_pct(100));
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(c, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_row(c, 12, LV_PART_MAIN);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    return c;
}
/* A label that shows a figure and keeps up with it. */
static lv_obj_t *live(lv_obj_t *l, figure_t what, uint32_t id)
{
    char t[96];
    fmt_figure(what, drone(id), t, sizeof t);
    lv_label_set_text(l, t);
    if (s_live_count < (int)(sizeof s_live / sizeof s_live[0])) {
        s_live[s_live_count].label = l;
        s_live[s_live_count].what = what;
        s_live[s_live_count++].id = id;
    }
    return l;
}
static lv_obj_t *pair(lv_obj_t *parent, const char *k, const char *v)
{
    lv_obj_t *r = middle(flex(parent, LV_FLEX_FLOW_ROW, 16));
    text(r, k, &aether_font_20, C_DIM);
    lv_obj_t *l = text(r, v, &aether_font_26, C_TEXT);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_set_flex_grow(l, 1);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    return l;
}

/* Seen from above: four rotors on crossed arms. */
static void drone_icon(lv_obj_t *parent, uint32_t colour)
{
    static const lv_point_precise_t ARM[2][2] = {{{24, 24}, {56, 56}}, {{56, 24}, {24, 56}}};
    lv_obj_t *o = box(parent, C_BLACK, ICON / 2);
    lv_obj_set_size(o, ICON, ICON);
    for (int i = 0; i < 2; i++) {
        lv_obj_t *l = lv_line_create(o);
        lv_obj_set_style_line_width(l, 4, LV_PART_MAIN);
        lv_obj_set_style_line_color(l, lv_color_hex(colour), LV_PART_MAIN);
        lv_line_set_points(l, ARM[i], 2);
    }
    for (int i = 0; i < 4; i++) {
        lv_obj_t *r = box(o, C_BLACK, 10);
        lv_obj_set_size(r, 20, 20);
        lv_obj_set_style_border_width(r, 4, LV_PART_MAIN);
        lv_obj_set_style_border_color(r, lv_color_hex(colour), LV_PART_MAIN);
        lv_obj_set_pos(r, i & 1 ? 46 : 14, i & 2 ? 46 : 14);
    }
    lv_obj_t *body = box(o, colour, 6);
    lv_obj_set_size(body, 16, 20);
    lv_obj_set_pos(body, 32, 30);
}

static void act_cb(lv_event_t *e);
/* Any other value opens that drone. */
#define ACT_LISTEN 0u
#define ACT_WIFI   UINT32_MAX
static lv_obj_t *press(lv_obj_t *parent, uint32_t bg, uint32_t v)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(b, 16, LV_PART_MAIN);
    lv_obj_set_width(b, lv_pct(100));
    lv_obj_set_style_min_height(b, OS_ROW_MIN, LV_PART_MAIN);
    lv_obj_add_event_cb(b, act_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)v);
    return b;
}

/* -------------------------------------------------------------------- list */

static const char *error_text(void)
{
    switch (s.err) {
    case DR_WIFI_ON:
        return T(T_WIFI_ON);
    case DR_NO_RADIO:
        return T(T_NO_RADIO);
    case DR_NO_MEMORY:
        return T(T_NO_MEMORY);
    default:
        return T(T_RADIO_FAILED);
    }
}
static int bars_of(float db)
{
    return 1 + (db >= 7) + (db >= 14) + (db >= 22);
}
static void set_bars(int i)
{
    const dr_drone_t *d = drone(s_bars[i].id);
    for (int k = 0; d && k < 4; k++) {
        const bool on = k < bars_of(d->snr_db);
        lv_obj_set_style_bg_color(s_bars[i].bar[k], lv_color_hex(on ? C_GOOD : C_LINE), LV_PART_MAIN);
    }
}
static void signal_bars(lv_obj_t *row, uint32_t id)
{
    lv_obj_t *o = box(row, C_BLACK, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_size(o, 44, 44);
    s_bars[s_bars_count].id = id;
    for (int k = 0; k < 4; k++) {
        lv_obj_t *b = box(o, C_LINE, 2);
        const int h = 14 + 10 * k;
        lv_obj_set_size(b, 8, h);
        lv_obj_set_pos(b, 12 * k, 44 - h);
        s_bars[s_bars_count].bar[k] = b;
    }
    set_bars(s_bars_count++);
}

static void drone_row(lv_obj_t *list, const dr_drone_t *d)
{
    char t[64];
    const bool now = here(d);
    lv_obj_t *row = press(list, s_wide && d->id == s_open ? C_BTN : C_CARD, d->id);
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(row, 20, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(row, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_column(row, 20, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    middle(row);
    drone_icon(row, colour_of(d));
    lv_obj_t *mid = grow_column(row);
    fmt_name(d, t, sizeof t);
    wrap_text(mid, t, &aether_font_26, now ? C_TEXT : C_DIM);
    if (now) {
        live(wrap_text(mid, "", &aether_font_20, colour_of(d)), F_STATE, d->id);
    }
    live(wrap_text(mid, "", &aether_font_20, C_DIM), F_RADIO_AGO, d->id);
    if (now) {
        signal_bars(row, d->id);
    }
}
/* The drones of one of the two sections: the place of the newest, in the
 * order they were first heard, so that rows do not jump about. */
static int section(uint8_t *order, bool now)
{
    int n = 0;
    for (int i = 0; i < DR_DRONES; i++) {
        const dr_drone_t *d = &s.track.drone[i];
        if (!d->id || !d->shown || here(d) != now) {
            continue;
        }
        int k = n++;
        while (k > 0 && (now ? s.track.drone[order[k - 1]].id > d->id
                             : s.track.drone[order[k - 1]].last < d->last)) {
            order[k] = order[k - 1];
            k--;
        }
        order[k] = (uint8_t)i;
    }
    return n;
}

/* A ring of dots, one lit, that moves with the tick. Not lv_spinner: that one
 * is drawn anew every frame, on the core that looks into the bursts. */
static void turn_ring(void)
{
    if (s_dot[0]) {
        lv_obj_set_style_bg_color(s_dot[s_lit], lv_color_hex(C_BTN), LV_PART_MAIN);
        s_lit = (s_lit + 1) % DOTS;
        lv_obj_set_style_bg_color(s_dot[s_lit], lv_color_hex(C_ACCENT), LV_PART_MAIN);
    }
}
static void ring(lv_obj_t *parent)
{
    lv_obj_t *o = box(parent, C_BLACK, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_size(o, RING, RING);
    for (int i = 0; i < DOTS; i++) {
        const float a = 6.2831853f * (float)i / DOTS;
        s_dot[i] = box(o, C_BTN, DOT / 2);
        lv_obj_set_size(s_dot[i], DOT, DOT);
        lv_obj_set_pos(s_dot[i], (int32_t)((RING - DOT) * (1 + sinf(a)) / 2),
            (int32_t)((RING - DOT) * (1 - cosf(a)) / 2));
    }
    turn_ring();
}

static void build_searching(lv_obj_t *page)
{
    lv_obj_t *o = flex(page, s_wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN, s_wide ? 48 : 32);
    lv_obj_set_flex_grow(o, 1);
    lv_obj_set_flex_align(o, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    if (s.listening) {
        ring(o);
    }
    lv_obj_t *words = s_wide ? grow_column(o) : flex(o, LV_FLEX_FLOW_COLUMN, 0);
    lv_obj_set_style_pad_row(words, 16, LV_PART_MAIN);
    const bool failed = !s.listening && s.err != DR_OK;
    lv_obj_t *l[4] = {wrap_text(words, failed ? error_text() : T(s.listening ? T_SEARCHING : T_PAUSED),
        failed ? &aether_font_26 : &aether_font_32, failed ? C_WARN : C_TEXT)};
    int n = 1;
    if (s.listening) {
        char t[32];
        l[n++] = live(wrap_text(words, "", &aether_font_26, C_ACCENT), F_ELAPSED, 0);
        snprintf(t, sizeof t, "2%c4 GHz · 2429%c5 MHz", os_i18n_lang() == OS_LANG_EN ? '.' : ',',
            os_i18n_lang() == OS_LANG_EN ? '.' : ',');
        l[n++] = wrap_text(words, t, &aether_font_20, C_DIM);
    }
    if (!failed) {
        l[n++] = wrap_text(words, T(T_SEARCHING_SUB), &aether_font_20, C_DIM);
    }
    for (int i = 0; i < n && !s_wide; i++) {
        lv_obj_set_style_text_align(l[i], LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    }
}
static void build_list(lv_obj_t *list)
{
    uint8_t order[DR_DRONES];
    char t[64];
    int n = section(order, true);
    lv_obj_t *head = flex(list, LV_FLEX_FLOW_ROW_WRAP, 16);
    lv_obj_set_style_pad_row(head, 4, LV_PART_MAIN);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    const int few = n ? T_NOW_ONE : T_NOW_NONE;
    snprintf(t, sizeof t, T(n > 1 ? T_NOW_MANY : few), n);
    text(head, t, &aether_font_32, C_TEXT);
    text(head, T(s.listening ? T_LISTENING : T_PAUSED), &aether_font_20, s.listening ? C_ACCENT : C_DIM);
    if (!s.listening && s.err != DR_OK) {
        wrap_text(list, error_text(), &aether_font_20, C_WARN);
    }
    for (int i = 0; i < n; i++) {
        drone_row(list, &s.track.drone[order[i]]);
    }
    n = section(order, false);
    if (n) {
        lv_obj_set_style_pad_top(wrap_text(list, T(T_BEFORE), &aether_font_20, C_DIM), 12, LV_PART_MAIN);
    }
    for (int i = 0; i < n; i++) {
        drone_row(list, &s.track.drone[order[i]]);
    }
}

/* ------------------------------------------------------------------- detail */

/* The last five minutes: a line where frames followed each other, nothing
 * where the drone was on its other channels. */
static void graph_points(void)
{
    const dr_drone_t *d = drone(s_open);
    int run = 0;
    int from = 0;
    int n = 0;
    int last = -100;
    for (int i = 0; i < DR_HISTORY && d; i++) {
        const int v = dr_signal(d, s_now, DR_HISTORY - 1 - i);
        if (v == DR_NO_SIGNAL) {
            continue;
        }
        if (n > from && i - last > BRIDGE + 1 && run < RUNS) {
            lv_line_set_points(s_run[run], s_points + from, (uint32_t)(n - from));
            lv_obj_set_hidden(s_run[run++], false);
            from = n;
        }
        const int db = LV_CLAMP(0, v, GRAPH_DB);
        const int x = 4 + i * (s_graph_w - 8) / (DR_HISTORY - 1);
        const int y = GRAPH_H - 6 - db * (GRAPH_H - 12) / GRAPH_DB;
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
static void signal_card(lv_obj_t *list, const dr_drone_t *d)
{
    lv_obj_t *c = card(list);
    lv_obj_t *r = middle(flex(c, LV_FLEX_FLOW_ROW, 16));
    lv_obj_t *k = text(r, T(T_SIGNAL), &aether_font_20, C_DIM);
    lv_obj_set_flex_grow(k, 1);
    live(text(r, "", &aether_font_32, C_TEXT), F_DB, d->id);
    lv_obj_update_layout(list);
    s_graph_w = lv_obj_get_width(c) - 48;
    lv_obj_t *frame = box(c, C_BLACK, 8);
    lv_obj_set_size(frame, s_graph_w, GRAPH_H);
    for (int i = 1; i < 4; i++) {
        lv_obj_t *l = box(frame, C_BTN, 0);
        lv_obj_set_size(l, s_graph_w, 1);
        lv_obj_set_pos(l, 0, GRAPH_H * i / 4);
    }
    for (int i = 0; i < RUNS; i++) {
        s_run[i] = lv_line_create(frame);
        lv_obj_set_style_line_width(s_run[i], 4, LV_PART_MAIN);
        lv_obj_set_style_line_color(s_run[i], lv_color_hex(here(d) ? C_GOOD : C_DIM), LV_PART_MAIN);
    }
    graph_points();
    r = flex(c, LV_FLEX_FLOW_ROW, 16);
    lv_obj_set_flex_grow(text(r, "-5 min", &aether_font_20, C_DIM), 1);
    text(r, T(T_NOW), &aether_font_20, C_DIM);
}
static void build_detail(lv_obj_t *list, const dr_drone_t *d)
{
    char t[64];
    const dr_msg_t *m = &d->msg;
    lv_obj_t *r = middle(flex(list, LV_FLEX_FLOW_ROW, 20));
    drone_icon(r, colour_of(d));
    lv_obj_t *mid = grow_column(r);
    fmt_name(d, t, sizeof t);
    wrap_text(mid, t, &aether_font_32, C_TEXT);
    live(wrap_text(mid, "", &aether_font_26, colour_of(d)), F_STATE, d->id);

    signal_card(list, d);

    lv_obj_t *c = card(list);
    pair(c, T(T_RADIO), radio(d, false));
    int data = d->empty ? T_EMPTY : T_UNREAD;
    if (m->kind == DR_MSG_ENCRYPTED || m->kind == DR_MSG_OPEN) {
        data = m->kind == DR_MSG_OPEN ? T_OPEN : T_ENCRYPTED;
    }
    pair(c, T(T_DATA), T(data));
    live(pair(c, T(T_LAST), ""), F_LAST, d->id);
    live(pair(c, T(T_SINCE_WHEN), ""), F_FIRST, d->id);
    live(pair(c, T(T_FRAMES), ""), F_FRAMES, d->id);
    snprintf(t, sizeof t, "%u%c%u MHz", (unsigned)(d->khz / 1000), os_i18n_lang() == OS_LANG_EN ? '.' : ',',
        (unsigned)(d->khz % 1000 / 100));
    pair(c, T(T_CHANNEL), t);

    if (m->kind != DR_MSG_OPEN) {
        if (m->kind == DR_MSG_ENCRYPTED || d->empty) {
            wrap_text(card(list), T(m->kind == DR_MSG_ENCRYPTED ? T_LOCKED : T_EMPTY_SUB), &aether_font_20, C_DIM);
        }
        return;
    }
    c = card(list);
    if (m->has_height) {
        live(pair(c, T(T_HEIGHT), ""), F_HEIGHT, d->id);
    }
    if (m->has_speed) {
        live(pair(c, T(T_SPEED), ""), F_SPEED, d->id);
    }
    if (m->has_position) {
        live(pair(c, T(T_DRONE), ""), F_DRONE, d->id);
    } else {
        pair(c, T(T_DRONE), T(T_NO_POSITION));
    }
    if (m->has_pilot) {
        live(pair(c, T(T_PILOT), ""), F_PILOT, d->id);
    } else {
        pair(c, T(T_PILOT), T(T_NO_POSITION));
    }
    if (m->has_position && m->has_pilot) {
        live(pair(c, T(T_BETWEEN), ""), F_BETWEEN, d->id);
    }
    if (m->serial[0]) {
        pair(c, T(T_SERIAL), m->serial);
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
    MIX(s_open);
    for (int i = 0; i < DR_DRONES; i++) {
        const dr_drone_t *d = &s.track.drone[i];
        if (!d->id || !d->shown) {
            continue;
        }
        const dr_msg_t *m = &d->msg;
        MIX(d->id);
        MIX(here(d) | flying(d) << 1 | d->empty << 2 | d->radio << 3 | m->kind << 6);
        MIX(m->has_position | m->has_height << 1 | m->has_speed << 2 | m->has_pilot << 3 | m->product << 8);
        MIX(m->session[0] | m->session[1] << 8 | m->session[2] << 16 | (uint32_t)m->session[3] << 24);
    }
    return h;
#undef MIX
}

static lv_obj_t *scroller(lv_obj_t *parent)
{
    lv_obj_t *o = flex(parent, LV_FLEX_FLOW_COLUMN, OS_TOUCH_GAP);
    lv_obj_set_clickable(o, true);
    lv_obj_set_scrollable(o, true);
    lv_obj_set_scroll_dir(o, LV_DIR_VER);
    return o;
}
static void footer(lv_obj_t *page)
{
    const bool wifi = !s.listening && s.err == DR_WIFI_ON;
    const int listen = wifi ? T_WIFI_TURN_OFF : T_LISTEN;
    lv_obj_t *b = press(page, s.listening ? C_BTN : C_ACCENT, wifi ? ACT_WIFI : ACT_LISTEN);
    lv_obj_center(
        text(b, T(s.listening ? T_STOP : listen), &aether_font_26, s.listening ? C_TEXT : C_DARK));
}

/* What a scroller holds, built anew inside it: it stays where it was. */
static lv_obj_t *refill(lv_obj_t *scroll)
{
    lv_obj_t *old = lv_obj_get_child(scroll, 0);
    lv_obj_t *body = flex(scroll, LV_FLEX_FLOW_COLUMN, OS_TOUCH_GAP);
    lv_obj_set_style_pad_right(body, s_wide ? 16 : 0, LV_PART_MAIN); /* the scroll bar's */
    if (old) {
        lv_obj_set_user_data(scroll, old);
    }
    return body;
}
static void refilled(lv_obj_t *scroll)
{
    lv_obj_t *old = (lv_obj_t *)lv_obj_get_user_data(scroll);
    lv_obj_set_user_data(scroll, NULL);
    if (old) {
        lv_obj_delete(old);
    }
}

typedef enum {
    P_SEARCHING,
    P_LIST,
    P_DETAIL,
    P_BOTH
} page_t;
/* The page's frame: what scrolls and the button's place. */
static void lay_out(page_t what)
{
    s_left = s_right = s_foot = NULL;
    lv_obj_set_scrollable(s_root, false);
    lv_obj_clean(s_root);
    s_page = flex(s_root, what == P_BOTH ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN, what == P_BOTH ? 24 : 12);
    lv_obj_set_height(s_page, lv_pct(100));
    lv_obj_set_style_pad_hor(s_page, 32, LV_PART_MAIN);
    lv_obj_set_style_pad_top(s_page, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(s_page, 20, LV_PART_MAIN);
    lv_obj_t *side = s_page;
    if (what == P_BOTH) {
        side = flex(s_page, LV_FLEX_FLOW_COLUMN, 12);
        lv_obj_set_size(side, 0, lv_pct(100));
        lv_obj_set_flex_grow(side, 4);
    }
    if (what == P_LIST || what == P_BOTH) {
        s_left = scroller(side);
        lv_obj_set_flex_grow(s_left, 1);
        s_foot = flex(side, LV_FLEX_FLOW_COLUMN, 0);
    }
    if (what == P_DETAIL || what == P_BOTH) {
        s_right = scroller(s_page);
        lv_obj_set_flex_grow(s_right, what == P_BOTH ? 5 : 1);
        if (what == P_BOTH) {
            lv_obj_set_size(s_right, 0, lv_pct(100));
        }
    }
}

static void render(void)
{
    static page_t shown;
    static uint32_t shown_drone;
    static int shown_w;
    s_pending = false;
    if (!s_root) {
        return;
    }
    uint8_t order[DR_DRONES];
    int total = section(order, true);
    if (!total) {
        total = section(order, false);
    }
    lv_obj_update_layout(s_root);
    const int w = lv_obj_get_width(s_root);
    s_wide = w > lv_obj_get_height(s_root);
    const dr_drone_t *d = drone(s_open);
    if (!d) {
        s_open = 0;
    }
    if (s_wide && !d && total) {
        d = &s.track.drone[order[0]]; /* beside the list there is always one */
        s_open = d->id;
    }
    s_signature = signature();
    s_live_count = s_bars_count = 0;
    s_run[0] = NULL;
    s_dot[0] = NULL;
    page_t what = P_SEARCHING;
    if (total) {
        const page_t one = d ? P_DETAIL : P_LIST;
        what = s_wide ? P_BOTH : one;
    }
    if (!s_page || what == P_SEARCHING || what != shown || w != shown_w) {
        lay_out(what);
        shown = what;
        shown_w = w;
    } else if (s_right && shown_drone != s_open) {
        lv_obj_scroll_to_y(s_right, 0, LV_ANIM_OFF);
    }
    shown_drone = s_open;
    if (what == P_SEARCHING) {
        build_searching(s_page);
        footer(s_page);
        return;
    }
    if (s_left) {
        build_list(refill(s_left));
        refilled(s_left);
        lv_obj_clean(s_foot);
        footer(s_foot);
    }
    if (s_right && d) {
        build_detail(refill(s_right), d);
        refilled(s_right);
    }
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
    dr_air_copy(&s);
    s_now = dr_ticks(&s, esp_timer_get_time());
    if (!s.ticks_us) {
        s_now = 0;
    }
}
static void tick_cb(lv_timer_t *t)
{
    (void)t;
    if (s_pending) {
        return;
    }
    fetch();
    if (signature() != s_signature) {
        request_render();
        return;
    }
    for (int i = 0; i < s_live_count; i++) {
        char v[96];
        fmt_figure(s_live[i].what, drone(s_live[i].id), v, sizeof v);
        lv_label_set_text(s_live[i].label, v);
    }
    for (int i = 0; i < s_bars_count; i++) {
        set_bars(i);
    }
    if (s_run[0]) {
        graph_points();
    }
    turn_ring();
}

/* ---------------------------------------------------------------- lifecycle */

static void act_cb(lv_event_t *e)
{
    const uint32_t v = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    if (v == ACT_LISTEN) {
        dr_air_listen(!s.listening);
    } else if (v == ACT_WIFI) {
        os_rf_wifi_off();
        dr_air_listen(true);
    } else {
        s_open = v;
    }
    fetch();
    request_render();
}
static void on_resize(lv_event_t *e)
{
    (void)e;
    request_render();
}
static void on_create(lv_obj_t *root)
{
    s_root = root;
    s_pending = false;
    s_open = 0;
    s_page = NULL;
    os_power_wake_lock(); /* it listens for minutes with nobody touching it */
    dr_air_start();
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
    dr_air_stop();
    os_power_wake_unlock();
    s_root = s_page = NULL;
}
static bool on_back(void)
{
    if (s_wide || !s_open) {
        return false;
    }
    s_open = 0;
    request_render();
    return true;
}

/* Its name, icon and colour are in apps/drones/manifest.json. */
static const aether_app_t APP = {
    .api = AETHER_API,
    .on_create = on_create,
    .on_destroy = on_destroy,
    .on_back = on_back,
};
AETHER_APP(APP) // NOLINT(bugprone-casting-through-void): the SDK's entry macro; C has no reinterpret_cast
