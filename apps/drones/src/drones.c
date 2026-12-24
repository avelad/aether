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
#include "os_appdata.h"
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
static enum { V_MAIN, V_SETTINGS, V_CHANNEL } s_view;
static dr_cfg_t s_cfg;
static lv_obj_t *s_page, *s_foot;
static lv_obj_t *s_left, *s_right; /* what scrolls: the list, the detail */

/* ----------------------------------------------------------------- settings */

#define SETTINGS_FILE "settings"
#define SETTINGS_1    1 /* the file's first byte */
#define CHOICES       4
static const uint16_t FIRST_S[] = {10, 20, 60};
static const uint16_t AGAIN_S[] = {0, 30, 60, 300};
static const uint32_t CHANNEL_KHZ[] = {2414500, DR_CHANNEL_KHZ, 2444500};
#define COUNT_OF(a) ((int)(sizeof(a) / sizeof((a)[0])))

static const dr_cfg_t DEFAULTS = {.links = true, .first_s = 20, .again_s = 60, .khz = DR_CHANNEL_KHZ};

/* The file holds places in the lists above, and one that is not in them is
 * the default's. */
static void settings_load(void)
{
    uint8_t b[5];
    s_cfg = DEFAULTS;
    if (os_appdata_read(SETTINGS_FILE, b, sizeof b) != (int)sizeof b || b[0] != SETTINGS_1) {
        return;
    }
    s_cfg.links = b[1] != 0;
    s_cfg.first_s = b[2] < COUNT_OF(FIRST_S) ? FIRST_S[b[2]] : s_cfg.first_s;
    s_cfg.again_s = b[3] < COUNT_OF(AGAIN_S) ? AGAIN_S[b[3]] : s_cfg.again_s;
    s_cfg.khz = b[4] < COUNT_OF(CHANNEL_KHZ) ? CHANNEL_KHZ[b[4]] : s_cfg.khz;
}
static void settings_changed(void)
{
    uint8_t b[5] = {SETTINGS_1, s_cfg.links};
    for (int i = 0; i < CHOICES; i++) {
        b[2] = i < COUNT_OF(FIRST_S) && FIRST_S[i] == s_cfg.first_s ? (uint8_t)i : b[2];
        b[3] = i < COUNT_OF(AGAIN_S) && AGAIN_S[i] == s_cfg.again_s ? (uint8_t)i : b[3];
        b[4] = i < COUNT_OF(CHANNEL_KHZ) && CHANNEL_KHZ[i] == s_cfg.khz ? (uint8_t)i : b[4];
    }
    os_appdata_write(SETTINGS_FILE, b, sizeof b);
    dr_air_set(&s_cfg);
}

/* ------------------------------------------------------------------ figures */

/* The labels that move, set again every half second. */
typedef enum {
    F_ELAPSED,
    F_LEFT,
    F_WHERE,
    F_RADIO_AGO,
    F_DB,
    F_LAST,
    F_FIRST,
    F_FRAMES,
    F_MHZ,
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
} s_bars[DR_DRONES + 1];
static int s_bars_count;
static lv_obj_t *s_dot[DOTS]; /* of the ring, while it is on screen */
static int s_lit;
static lv_obj_t *s_run[RUNS];
static lv_point_precise_t s_points[2 * DR_HISTORY];
static int s_graph_w;

static bool is_link(const dr_drone_t *d)
{
    return d->id == DR_LINK_ID;
}
static const dr_drone_t *drone(uint32_t id)
{
    if (id == DR_LINK_ID) {
        return s.link.id ? &s.link : NULL;
    }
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
    if (is_link(d)) {
        return C_WARN;
    }
    return flying(d) ? C_GOOD : C_TEXT;
}

static void fmt_ago(int seconds, char *out, size_t cap)
{
    snprintf(out, cap, T(seconds < 60 ? T_AGO_S : T_AGO_MIN), seconds < 60 ? seconds : seconds / 60);
}
static const char *fmt_mhz(uint32_t khz)
{
    static char t[24];
    const char point = os_i18n_lang() == OS_LANG_EN ? '.' : ',';
    if (khz % 1000) {
        snprintf(t, sizeof t, "%u%c%u MHz", (unsigned)(khz / 1000), point, (unsigned)(khz % 1000 / 100));
    } else {
        snprintf(t, sizeof t, "%u MHz", (unsigned)(khz / 1000));
    }
    return t;
}
static void fmt_name(const dr_drone_t *d, char *out, size_t cap)
{
    const uint8_t *k = d->msg.session;
    const char *model = d->msg.kind == DR_MSG_OPEN ? dr_model(d->msg.product) : NULL;
    if (is_link(d)) {
        snprintf(out, cap, "%s", T(T_LINK));
    } else if (model) {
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
    if (is_link(d)) {
        snprintf(out, cap, "%s", T(T_LINK_UNNAMED));
    } else if (!here(d)) {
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
    const char *r = is_link(d) ? T(T_VIDEO_LINK) : radio(d, true);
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
    if (what == F_LEFT) {
        const int64_t left = s.until_us - esp_timer_get_time();
        snprintf(out, cap, T(T_LEFT), s.until_us ? (int)LV_MAX(left / 1000000 + 1, 1) : s_cfg.first_s);
        return;
    }
    if (what == F_WHERE) {
        snprintf(out, cap, "2%c4 GHz · %s", os_i18n_lang() == OS_LANG_EN ? '.' : ',',
            s.round ? T(T_VIDEO_LINK) : fmt_mhz(s_cfg.khz));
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
    case F_MHZ:
        snprintf(out, cap, "%s", fmt_mhz(d->khz));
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
#define ACT_LISTEN   0u
#define ACT_WIFI     UINT32_MAX
#define ACT_SETTINGS (UINT32_MAX - 1)
#define ACT_CHANNELS (UINT32_MAX - 2)
#define ACT_LINKS    (UINT32_MAX - 3)
#define ACT_RESET    (UINT32_MAX - 4)
/* One of a setting's choices. */
#define ACT_FIRST(i)   (0xfffe0000u + (uint32_t)(i))
#define ACT_AGAIN(i)   (0xfffe0100u + (uint32_t)(i))
#define ACT_CHANNEL(i) (0xfffe0200u + (uint32_t)(i))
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
        const uint32_t lit = is_link(d) ? C_WARN : C_GOOD;
        lv_obj_set_style_bg_color(s_bars[i].bar[k], lv_color_hex(on ? lit : C_LINE), LV_PART_MAIN);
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
    if (is_link(d)) {
        lv_obj_set_style_border_width(row, 2, LV_PART_MAIN);
        lv_obj_set_style_border_color(row, lv_color_hex(C_WARN), LV_PART_MAIN);
    }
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

#define GEAR_W 64
/* A page's title, with the way to the settings at its end. */
static void heading(lv_obj_t *page, const char *title, bool state)
{
    lv_obj_t *head = middle(flex(page, LV_FLEX_FLOW_ROW, 16));
    lv_obj_t *l = wrap_text(head, title, &aether_font_32, C_TEXT);
    lv_obj_set_width(l, 0);
    lv_obj_set_flex_grow(l, 1);
    if (state) {
        text(head, T(s.listening ? T_LISTENING : T_PAUSED), &aether_font_20, s.listening ? C_ACCENT : C_DIM);
    }
    lv_obj_t *b = press(head, C_BLACK, ACT_SETTINGS);
    lv_obj_set_size(b, GEAR_W, OS_ROW_MIN);
    lv_obj_set_ext_click_area(b, (OS_ROW_MIN - GEAR_W) / 2);
    lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_pad_all(b, 0, LV_PART_MAIN);
    lv_obj_align(text(b, LV_SYMBOL_SETTINGS, &aether_font_32, C_TEXT), LV_ALIGN_RIGHT_MID, 0, 0);
}
static void build_searching(lv_obj_t *page)
{
    heading(page, T(T_TITLE), false);
    lv_obj_t *o = flex(page, s_wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN, s_wide ? 48 : 32);
    lv_obj_set_flex_grow(o, 1);
    lv_obj_set_flex_align(o, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    if (s.listening) {
        ring(o);
    }
    lv_obj_t *words = s_wide ? grow_column(o) : flex(o, LV_FLEX_FLOW_COLUMN, 0);
    lv_obj_set_style_pad_row(words, 16, LV_PART_MAIN);
    const bool failed = !s.listening && s.err != DR_OK;
    const int looking = s.first ? T_SEARCHING_NEAR : T_SEARCHING;
    lv_obj_t *l[4] = {wrap_text(words, failed ? error_text() : T(s.listening ? looking : T_PAUSED),
        failed ? &aether_font_26 : &aether_font_32, failed ? C_WARN : C_TEXT)};
    int n = 1;
    if (s.listening) {
        l[n++] = live(wrap_text(words, "", &aether_font_26, C_ACCENT), s.first ? F_LEFT : F_ELAPSED, 0);
        if (!s.first) {
            l[n++] = live(wrap_text(words, "", &aether_font_20, C_DIM), F_WHERE, 0);
        }
    }
    if (s.listening && s.first) {
        char t[200];
        snprintf(t, sizeof t, T(T_SEARCHING_NEAR_SUB), fmt_mhz(s_cfg.khz));
        l[n++] = wrap_text(words, t, &aether_font_20, C_DIM);
    } else if (!failed) {
        l[n++] = wrap_text(words, T(s_cfg.links ? T_SEARCHING_SUB_LINKS : T_SEARCHING_SUB), &aether_font_20, C_DIM);
    }
    for (int i = 0; i < n && !s_wide; i++) {
        lv_obj_set_style_text_align(l[i], LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    }
}
/* The link's row and what is being done about it, side by side when the list
 * has all the width. */
static void link_cards(lv_obj_t *list)
{
    const bool pair_up = s_wide && !s_open && s.listening;
    if (pair_up) {
        list = flex(list, LV_FLEX_FLOW_ROW, OS_TOUCH_GAP);
        lv_obj_set_flex_align(list, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    }
    drone_row(list, &s.link);
    if (s.listening) {
        lv_obj_t *c = card(list);
        wrap_text(c, T(T_IDENTIFYING), &aether_font_26, C_ACCENT);
        wrap_text(c, T(T_IDENTIFYING_SUB), &aether_font_20, C_DIM);
    }
    for (int i = 0; pair_up && i < 2; i++) {
        lv_obj_set_width(lv_obj_get_child(list, i), 0);
        lv_obj_set_flex_grow(lv_obj_get_child(list, i), 1);
    }
}
static void build_list(lv_obj_t *list)
{
    uint8_t order[DR_DRONES];
    char t[64];
    int n = section(order, true);
    const int few = n ? T_NOW_ONE : T_NOW_NONE;
    snprintf(t, sizeof t, T(n > 1 ? T_NOW_MANY : few), n);
    heading(list, s.link.id ? T(T_LINK_NEAR) : t, !s_wide || !s_open);
    if (!s.listening && s.err != DR_OK) {
        wrap_text(list, error_text(), &aether_font_20, C_WARN);
    }
    if (s.link.id) {
        link_cards(list);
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
    const uint32_t good = is_link(d) ? C_WARN : C_GOOD;
    const uint32_t line = here(d) ? good : C_DIM;
    for (int i = 0; i < RUNS; i++) {
        s_run[i] = lv_line_create(frame);
        lv_obj_set_style_line_width(s_run[i], 4, LV_PART_MAIN);
        lv_obj_set_style_line_color(s_run[i], lv_color_hex(line), LV_PART_MAIN);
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
    if (is_link(d)) {
        pair(c, T(T_DETECTED_BY), T(T_VIDEO_LINK));
        live(pair(c, T(T_LAST_SIGNAL), ""), F_LAST, d->id);
        live(pair(c, T(T_SINCE_WHEN), ""), F_FIRST, d->id);
        live(pair(c, T(T_FREQUENCY), ""), F_MHZ, d->id);
        wrap_text(card(list), T(T_LINK_SUB), &aether_font_20, C_DIM);
        return;
    }
    pair(c, T(T_RADIO), radio(d, false));
    int data = d->empty ? T_EMPTY : T_UNREAD;
    if (m->kind == DR_MSG_ENCRYPTED || m->kind == DR_MSG_OPEN) {
        data = m->kind == DR_MSG_OPEN ? T_OPEN : T_ENCRYPTED;
    }
    pair(c, T(T_DATA), T(data));
    live(pair(c, T(T_LAST), ""), F_LAST, d->id);
    live(pair(c, T(T_SINCE_WHEN), ""), F_FIRST, d->id);
    live(pair(c, T(T_FRAMES), ""), F_FRAMES, d->id);
    pair(c, T(T_CHANNEL), fmt_mhz(d->khz));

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

/* ---------------------------------------------------------- settings' pages */

static lv_obj_t *setting(lv_obj_t *list, const char *title)
{
    lv_obj_t *c = card(list);
    if (s_wide) {
        lv_obj_set_width(c, lv_pct(49));
    }
    wrap_text(c, title, &aether_font_26, C_TEXT);
    return c;
}
/* The choices of a setting, in seconds, the one in force lit. */
static void choices(lv_obj_t *c, const uint16_t *seconds, int n, uint16_t now, uint32_t act)
{
    lv_obj_t *r = flex(c, LV_FLEX_FLOW_ROW, OS_TOUCH_GAP);
    for (int i = 0; i < n; i++) {
        char t[16];
        const bool on = seconds[i] == now;
        lv_obj_t *b = press(r, on ? C_ACCENT : C_BTN, act + (uint32_t)i);
        lv_obj_set_width(b, 0);
        lv_obj_set_flex_grow(b, 1);
        lv_obj_set_style_pad_hor(b, 0, LV_PART_MAIN);
        if (seconds[i] < 60) {
            snprintf(t, sizeof t, "%d s", seconds[i]);
        } else {
            snprintf(t, sizeof t, "%d min", seconds[i] / 60);
        }
        lv_obj_center(text(b, seconds[i] ? t : T(T_NEVER), &aether_font_20, on ? C_DARK : C_TEXT));
    }
}
/* A row that is pressed: two lines, and at its end a chevron or a mark. */
static lv_obj_t *option(lv_obj_t *list, const char *title, const char *sub, uint32_t act)
{
    lv_obj_t *row = press(list, C_CARD, act);
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(row, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_column(row, 16, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    middle(row);
    lv_obj_t *mid = grow_column(row);
    wrap_text(mid, title, &aether_font_26, C_TEXT);
    wrap_text(mid, sub, &aether_font_20, C_DIM);
    return row;
}
static void build_settings(lv_obj_t *list)
{
    wrap_text(list, T(T_SETTINGS), &aether_font_32, C_TEXT);
    lv_obj_t *o = flex(list, s_wide ? LV_FLEX_FLOW_ROW_WRAP : LV_FLEX_FLOW_COLUMN, OS_TOUCH_GAP);
    if (s_wide) {
        lv_obj_set_flex_align(o, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    }
    lv_obj_t *c = box(o, C_CARD, 16);
    lv_obj_set_size(c, lv_pct(s_wide ? 49 : 100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(c, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_column(c, 16, LV_PART_MAIN);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_ROW);
    middle(c);
    lv_obj_t *mid = grow_column(c);
    wrap_text(mid, T(T_WARN_LINKS), &aether_font_26, C_TEXT);
    wrap_text(mid, T(T_WARN_LINKS_SUB), &aether_font_20, C_DIM);
    lv_obj_t *sw = lv_switch_create(c);
    lv_obj_set_size(sw, 96, 52);
    lv_obj_set_ext_click_area(sw, 24);
    lv_obj_set_style_bg_color(sw, lv_color_hex(C_ACCENT), (lv_style_selector_t)LV_PART_INDICATOR | LV_STATE_CHECKED);
    if (s_cfg.links) {
        lv_obj_add_state(sw, LV_STATE_CHECKED);
    }
    lv_obj_add_event_cb(sw, act_cb, LV_EVENT_VALUE_CHANGED, (void *)(uintptr_t)ACT_LINKS);
    if (s_cfg.links) {
        choices(setting(o, T(T_FIRST)), FIRST_S, COUNT_OF(FIRST_S), s_cfg.first_s, ACT_FIRST(0));
        c = setting(o, T(T_AGAIN));
        choices(c, AGAIN_S, COUNT_OF(AGAIN_S), s_cfg.again_s, ACT_AGAIN(0));
        wrap_text(c, T(T_AGAIN_SUB), &aether_font_20, C_DIM);
    }
    lv_obj_t *row = option(o, T(T_DRONEID_CHANNEL), fmt_mhz(s_cfg.khz), ACT_CHANNELS);
    if (s_wide) {
        lv_obj_set_width(row, lv_pct(49));
    }
    text(row, LV_SYMBOL_RIGHT, &aether_font_26, C_DIM);
    lv_obj_t *b = press(list, C_BTN, ACT_RESET);
    lv_obj_center(text(b, T(T_RESET), &aether_font_26, C_TEXT));
}
static void build_channels(lv_obj_t *list)
{
    wrap_text(list, T(T_DRONEID_CHANNEL), &aether_font_32, C_TEXT);
    for (int i = 0; i < COUNT_OF(CHANNEL_KHZ); i++) {
        const bool on = CHANNEL_KHZ[i] == s_cfg.khz;
        const bool both = CHANNEL_KHZ[i] == DR_CHANNEL_KHZ;
        lv_obj_t *row = option(list, fmt_mhz(CHANNEL_KHZ[i]), T(both ? T_ALL_KINDS : T_NEWER_KINDS), ACT_CHANNEL(i));
        lv_obj_t *mark = box(row, C_CARD, 18);
        lv_obj_set_size(mark, 36, 36);
        lv_obj_set_style_border_width(mark, on ? 11 : 4, LV_PART_MAIN);
        lv_obj_set_style_border_color(mark, lv_color_hex(on ? C_ACCENT : C_LINE), LV_PART_MAIN);
    }
    wrap_text(card(list), T(T_CHANNEL_SUB), &aether_font_20, C_DIM);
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
    MIX(s_view);
    MIX(s.first);
    MIX(s.link.id);
    MIX(s_cfg.links | s_cfg.first_s << 1 | s_cfg.again_s << 16);
    MIX(s_cfg.khz);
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
    P_BOTH,
    P_SETTINGS,
    P_CHANNEL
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
    if (what != P_DETAIL && what != P_SEARCHING) {
        s_left = scroller(side);
        lv_obj_set_flex_grow(s_left, 1);
    }
    if (what == P_LIST || what == P_BOTH) {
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
    total += s.link.id != 0;
    lv_obj_update_layout(s_root);
    const int w = lv_obj_get_width(s_root);
    s_wide = w > lv_obj_get_height(s_root);
    const dr_drone_t *d = drone(s_open);
    if (!d) {
        s_open = 0;
    }
    if (s_wide && !d && total && !s.link.id) {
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
        what = s_wide && d ? P_BOTH : one;
    }
    if (s_view != V_MAIN) {
        what = s_view == V_SETTINGS ? P_SETTINGS : P_CHANNEL;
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
    if (s_view != V_MAIN) {
        lv_obj_t *body = refill(s_left);
        if (s_view == V_SETTINGS) {
            build_settings(body);
        } else {
            build_channels(body);
        }
        refilled(s_left);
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

/* A press on the settings' pages; false when it is none of theirs. */
static bool act_setting(uint32_t v)
{
    const uint32_t i = v & 0xff;
    switch (v) {
    case ACT_SETTINGS:
        s_view = V_SETTINGS;
        return true;
    case ACT_CHANNELS:
        s_view = V_CHANNEL;
        return true;
    case ACT_LINKS:
        s_cfg.links = !s_cfg.links;
        break;
    case ACT_RESET:
        s_cfg = DEFAULTS;
        break;
    default:
        if (v - i == ACT_FIRST(0) && i < COUNT_OF(FIRST_S)) {
            s_cfg.first_s = FIRST_S[i];
        } else if (v - i == ACT_AGAIN(0) && i < COUNT_OF(AGAIN_S)) {
            s_cfg.again_s = AGAIN_S[i];
        } else if (v - i == ACT_CHANNEL(0) && i < COUNT_OF(CHANNEL_KHZ)) {
            s_cfg.khz = CHANNEL_KHZ[i];
        } else {
            return false;
        }
    }
    settings_changed();
    return true;
}
static void act_cb(lv_event_t *e)
{
    const uint32_t v = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    if (v == ACT_LISTEN) {
        dr_air_listen(!s.listening);
    } else if (v == ACT_WIFI) {
        os_rf_wifi_off();
        dr_air_listen(true);
    } else if (!act_setting(v)) {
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
    s_view = V_MAIN;
    settings_load();
    os_power_wake_lock(); /* it listens for minutes with nobody touching it */
    dr_air_start(&s_cfg);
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
    if (s_view != V_MAIN) {
        s_view = s_view == V_CHANNEL ? V_SETTINGS : V_MAIN;
        request_render();
        return true;
    }
    if (!s_open || (s_wide && !s.link.id)) {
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
