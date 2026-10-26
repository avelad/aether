/*
 * app_adsb — aircraft broadcasting ADS-B on 1090 MHz, heard by the LR2021.
 *
 * The receiver is svc_adsb's, not this app's (svc_adsb.h says why): this
 * screen switches it on from its own button, shows what it heard, and leaves
 * it running when you go to the map. It is off at every boot.
 *
 * What Mode S does NOT say is not invented here: an aircraft that has sent
 * only its address and altitude reads "no position", and the registration and
 * type appear only when the owner has put a database on the card.
 *
 * Mockup: shown in the chat on 2026-10-26 (list, radar, detail, antenna note,
 * landscape) -- mockups do not live in the repo.
 */
#include "app_adsb.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lvgl.h"

#include "aether_font.h"
#include "aether_icons.h"
#include "adsb.h"
#include "app_maps.h"
#include "esp_attr.h"
#include "os_core.h"
#include "os_empty.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_metrics.h"
#include "os_power.h"
#include "os_svc.h"
#include "svc_adsb.h"
#include "svc_gnss.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#include "app_adsb_i18n_T.inc"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}
static const char *adsb_name(void) { return T(T_NAME); }

/* --------------------------------------------------------------- palette */

#define C_TEXT    0xe6edf3
#define C_DIM     0x98a5b4
#define C_CARD    0x161b22
#define C_EDGE    0x29323e
#define C_ACCENT  0x1f6feb
#define C_AMBER   0xf0b849
#define C_RED     0xff7b72
/* Altitude bands, the same three on the list, the radar and the map. */
#define C_LOW     0xf0a030          /* below 10,000 ft */
#define C_MID     0x3fc1b0          /* 10,000 to 30,000 ft */
#define C_HIGH    0x8f8cff          /* above 30,000 ft */

static uint32_t alt_colour(const adsb_aircraft_t *a)
{
    if (!a->has_alt) return C_DIM;
    return a->alt_ft < 10000 ? C_LOW : a->alt_ft <= 30000 ? C_MID : C_HIGH;
}

/* ------------------------------------------------------------- formatting */

static char dec_sep(void) { return os_i18n_lang() == OS_LANG_EN ? '.' : ','; }

static void localise(char *s)
{
    if (dec_sep() == '.') return;
    for (; *s; s++) if (*s == '.') *s = dec_sep();
}

/* Thousands with a no-break space: "37 350 ft" reads the same way in all six
 * languages, where a comma or a period would mean opposite things. U+00A0,
 * not the thinner U+202F: the UI faces carry Latin-1 and not the latter. */
static void fmt_grouped(char *out, size_t cap, int32_t v, const char *unit)
{
    const int32_t a = v < 0 ? -v : v;
    if (a >= 1000) snprintf(out, cap, "%s%d\xC2\xA0%03d %s", v < 0 ? "-" : "", (int)(a / 1000), (int)(a % 1000), unit);
    else snprintf(out, cap, "%d %s", (int)v, unit);
}

static int32_t ft_to_m(int32_t ft) { return (int32_t)lround(ft * 0.3048); }

/* Feet, which is what the aircraft says and the controller hears, and the
 * metres most people here think in beside them. */
static void fmt_ft_m(char *out, size_t cap, int32_t ft)
{
    char f[24], m[24];
    fmt_grouped(f, sizeof f, ft, "ft");
    fmt_grouped(m, sizeof m, ft_to_m(ft), "m");
    snprintf(out, cap, "%s \xC2\xB7 %s", f, m);
}

static void fmt_alt(char *out, size_t cap, const adsb_aircraft_t *a)
{
    if (!a->has_alt) { snprintf(out, cap, "\xE2\x80\x94"); return; }
    if (a->on_ground) { snprintf(out, cap, "%s", T(T_GROUND)); return; }
    /* A flight level from 18,000 ft, as the aircraft is cleared to it; the
     * metres beside it either way. */
    if (a->alt_ft >= 18000) {
        char m[24];
        fmt_grouped(m, sizeof m, ft_to_m(a->alt_ft), "m");
        snprintf(out, cap, "FL%03d \xC2\xB7 %s", (int)((a->alt_ft + 50) / 100), m);
    } else {
        fmt_ft_m(out, cap, a->alt_ft);
    }
}

static void fmt_km(char *out, size_t cap, double m)
{
    if (m < 10000) snprintf(out, cap, "%.1f km", m / 1000.0);
    else snprintf(out, cap, "%.0f km", m / 1000.0);
    localise(out);
}

static const char *compass8(double deg)
{
    static const char *const P[] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
    return P[((int)floor((deg + 22.5) / 45.0)) & 7];
}

/* The name that identifies an aircraft across the list, the detail and the map:
 * its callsign once heard, its address until then. */
static void ident(const adsb_aircraft_t *a, char *out, size_t cap)
{
    if (a->callsign[0]) snprintf(out, cap, "%s", a->callsign);
    else snprintf(out, cap, "%06lX", (unsigned long)a->icao);
}

static bool emergency_squawk(const char *sq)
{
    return !strcmp(sq, "7500") || !strcmp(sq, "7600") || !strcmp(sq, "7700");
}

/* ------------------------------------------------------------------ state */

static lv_obj_t *s_root, *s_header, *s_stats, *s_body, *s_list, *s_radar_box, *s_radar;
static lv_obj_t *s_n_air, *s_n_pos, *s_n_rate, *s_inline;
static lv_obj_t *s_state, *s_state_text, *s_state_btn, *s_state_btn_label, *s_state_short;
static lv_obj_t *s_tab_list, *s_tab_radar, *s_tabs;
static lv_obj_t *s_range_box, *s_radar_note, *s_empty;
static lv_timer_t *s_tick;
static bool s_wide, s_show_radar;
static int s_range_km = 50;
static bool s_gnss_held;

static uint32_t s_detail_icao;
static bool s_map_origin;

typedef struct {
    uint32_t icao;
    lv_obj_t *row, *title, *sub, *alt, *where;
    bool live;
} arow_t;
EXT_RAM_BSS_ATTR static arow_t s_rows[ADSB_MAX];

/* ---------------------------------------------------------------- pieces */

static lv_obj_t *plain(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(o, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(o, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(o, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_clickable(o, false);
    return o;
}

static lv_obj_t *text(lv_obj_t *parent, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), LV_PART_MAIN);
    return l;
}

static void set_text(lv_obj_t *l, const char *s)
{
    if (strcmp(lv_label_get_text(l), s) != 0) lv_label_set_text(l, s);
}

static lv_obj_t *chip(lv_obj_t *parent, const char *label, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_height(b, OS_CHIP_H);
    lv_obj_set_ext_click_area(b, OS_CHIP_EXT);
    lv_obj_set_style_radius(b, OS_CHIP_H / 2, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(b, 24, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, label);
    lv_obj_set_style_text_font(l, &aether_font_20, LV_PART_MAIN);
    lv_obj_center(l);
    return b;
}

static void chip_paint(lv_obj_t *b, bool on)
{
    if (b) lv_obj_set_style_bg_color(b, lv_color_hex(on ? C_ACCENT : 0x21262d), LV_PART_MAIN);
}

/* ---------------------------------------------------------------- detail */

static lv_obj_t *s_detail_root, *s_detail_title, *s_detail_sub, *s_detail_grid;
static lv_obj_t *s_detail_vals[16];
static lv_obj_t *s_detail_map;
/* Opened from the map's card: "Back to map" is the way to the map, and a
 * second "View on map" beside it would be the same place twice. */
static bool s_detail_from_map;
static lv_obj_t *s_detail_airline_sub;
static lv_timer_t *s_detail_tick;
static double s_map_lat, s_map_lon;

static const adsb_aircraft_t *detail_find(void)
{
    return adsb_table_find_c(svc_adsb_table(), s_detail_icao);
}

static bool detail_back(void) { return s_map_origin && app_maps_return(); }
static void return_map_cb(lv_event_t *e) { (void)e; detail_back(); }

static void map_open(lv_event_t *e)
{
    (void)e;
    os_haptic_tick();
    app_maps_focus_adsb(s_detail_icao, s_map_lat, s_map_lon);
    os_app_open("maps");
}

enum { F_AIRLINE, F_ALT, F_GNSS, F_SPEED, F_TRACK, F_VRATE, F_SQUAWK, F_SEL, F_DIST, F_POS, F_SIGNAL, F_COUNT };

static lv_obj_t *detail_field(lv_obj_t *grid, int caption, bool wide)
{
    lv_obj_t *cell = lv_obj_create(grid);
    lv_obj_set_size(cell, wide ? LV_PCT(100) : LV_PCT(48), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(cell, lv_color_hex(C_CARD), LV_PART_MAIN);
    lv_obj_set_style_border_width(cell, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(cell, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_all(cell, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_row(cell, 6, LV_PART_MAIN);
    lv_obj_set_flex_flow(cell, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(cell, false);
    lv_obj_set_clickable(cell, false);
    lv_obj_t *c = text(cell, &aether_font_20, C_DIM);
    lv_label_set_text(c, T(caption));
    lv_obj_set_width(c, LV_PCT(100));
    lv_label_set_long_mode(c, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_t *v = text(cell, &aether_font_26, C_TEXT);
    lv_obj_set_width(v, LV_PCT(100));
    lv_label_set_long_mode(v, LV_LABEL_LONG_MODE_WRAP);
    lv_label_set_text(v, "");
    return v;
}

static void detail_cell(int f, const char *v, uint32_t colour)
{
    lv_obj_t *l = s_detail_vals[f];
    if (!l) return;
    lv_obj_t *cell = lv_obj_get_parent(l);
    lv_obj_set_hidden(cell, v == NULL);
    if (!v) return;
    set_text(l, v);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), LV_PART_MAIN);
}

static void detail_refresh(void)
{
    if (!s_detail_root) return;
    svc_adsb_poll(0);
    const adsb_aircraft_t *a = detail_find();
    if (!a) {
        set_text(s_detail_sub, T(T_GONE));
        lv_obj_set_hidden(s_detail_grid, true);
        if (s_detail_map) lv_obj_set_hidden(s_detail_map, true);
        return;
    }
    lv_obj_set_hidden(s_detail_grid, false);
    char buf[128], b2[48];

    ident(a, buf, sizeof buf);
    set_text(s_detail_title, buf);

    /* Who it is: address, state of registry, then what the card knows. */
    const char *cc = adsb_country(a->icao);
    int k = snprintf(buf, sizeof buf, "ICAO %06lX", (unsigned long)a->icao);
    if (cc) k += snprintf(buf + k, sizeof buf - (size_t)k, " \xC2\xB7 %s", cc);
    if (a->category && (size_t)k < sizeof buf)
        k += snprintf(buf + k, sizeof buf - (size_t)k, " \xC2\xB7 %X%u", a->category >> 4,
                      (unsigned)(a->category & 15));
    svc_adsb_info_t info;
    if (svc_adsb_lookup(a->icao, &info) && (size_t)k < sizeof buf) {
        if (info.reg[0]) k += snprintf(buf + k, sizeof buf - (size_t)k, "\n%s", info.reg);
        if (info.type[0] && (size_t)k < sizeof buf)
            k += snprintf(buf + k, sizeof buf - (size_t)k, " \xC2\xB7 %s", info.type);
        if (info.desc[0] && (size_t)k < sizeof buf)
            snprintf(buf + k, sizeof buf - (size_t)k, " \xC2\xB7 %s", info.desc);
    }
    set_text(s_detail_sub, buf);

    adsb_operator_t op;
    if (a->callsign[0] && svc_adsb_operator(a->callsign, &op)) {
        detail_cell(F_AIRLINE, op.radio[0] ? op.radio : op.name, C_TEXT);
        snprintf(buf, sizeof buf, "%s%s%s", op.radio[0] ? op.name : "",
                 op.radio[0] && op.country[0] ? " \xC2\xB7 " : "", op.country);
        set_text(s_detail_airline_sub, buf);
        lv_obj_set_hidden(s_detail_airline_sub, buf[0] == '\0');
    } else {
        detail_cell(F_AIRLINE, NULL, 0);
    }

    fmt_alt(buf, sizeof buf, a);
    detail_cell(F_ALT, buf, alt_colour(a));
    if (a->has_gnss_alt) { fmt_ft_m(buf, sizeof buf, a->gnss_alt_ft); detail_cell(F_GNSS, buf, C_TEXT); }
    else detail_cell(F_GNSS, NULL, 0);

    if (a->has_speed) {
        snprintf(buf, sizeof buf, "%.0f kt \xC2\xB7 %.0f km/h%s", a->speed_kt, a->speed_kt * 1.852,
                 a->speed_is_air ? " (TAS)" : "");
        detail_cell(F_SPEED, buf, C_TEXT);
    } else detail_cell(F_SPEED, NULL, 0);
    if (a->has_track) {
        snprintf(buf, sizeof buf, "%03.0f\xC2\xB0 %s", a->track_deg, compass8(a->track_deg));
        detail_cell(F_TRACK, buf, C_TEXT);
    } else detail_cell(F_TRACK, NULL, 0);
    if (a->has_vrate) {
        snprintf(buf, sizeof buf, "%+d ft/min \xC2\xB7 %+.1f m/s", (int)a->vrate_fpm,
                 a->vrate_fpm * 0.3048 / 60.0);
        localise(buf);
        detail_cell(F_VRATE, buf, a->vrate_fpm > 256 ? 0x7ee2a0 : a->vrate_fpm < -256 ? C_AMBER : C_TEXT);
    } else detail_cell(F_VRATE, NULL, 0);
    if (a->squawk[0]) {
        const bool e = emergency_squawk(a->squawk) || a->emergency;
        detail_cell(F_SQUAWK, a->squawk, e ? C_RED : C_TEXT);
    } else detail_cell(F_SQUAWK, NULL, 0);
    if (a->has_sel_alt) { fmt_ft_m(buf, sizeof buf, a->sel_alt_ft); detail_cell(F_SEL, buf, C_TEXT); }
    else detail_cell(F_SEL, NULL, 0);

    double rlat, rlon;
    if (a->has_pos && svc_adsb_reference(&rlat, &rlon)) {
        const double d = adsb_distance_m(rlat, rlon, a->lat, a->lon);
        const double b = adsb_bearing_deg(rlat, rlon, a->lat, a->lon);
        fmt_km(b2, sizeof b2, d);
        snprintf(buf, sizeof buf, "%s \xC2\xB7 %03.0f\xC2\xB0 %s", b2, b, compass8(b));
        detail_cell(F_DIST, buf, C_TEXT);
    } else detail_cell(F_DIST, NULL, 0);
    if (a->has_pos) {
        snprintf(buf, sizeof buf, "%.4f, %.4f", a->lat, a->lon);
        if (dec_sep() != '.') {
            /* Two numbers with decimal commas need a different separator. */
            snprintf(buf, sizeof buf, "%.4f; %.4f", a->lat, a->lon);
            localise(buf);
        }
        detail_cell(F_POS, buf, C_TEXT);
    } else detail_cell(F_POS, T(T_NO_POS), C_AMBER);

    const uint32_t now = (uint32_t)(lv_tick_get());
    (void)now;
    snprintf(buf, sizeof buf, "%.1f dBm \xC2\xB7 %lu %s", a->rssi_x2 / 2.0,
             (unsigned long)a->msgs, T(T_MSGS));
    localise(buf);
    detail_cell(F_SIGNAL, buf, C_TEXT);

    if (s_detail_map) {
        lv_obj_set_hidden(s_detail_map, !a->has_pos || s_detail_from_map);
        s_map_lat = a->lat;
        s_map_lon = a->lon;
    }
}

static void detail_tick(lv_timer_t *t) { (void)t; detail_refresh(); }

static void detail_create(lv_obj_t *root)
{
    s_detail_root = root;
    lv_obj_set_scrollable(root, true);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 16, LV_PART_MAIN);

    s_detail_from_map = s_map_origin && app_maps_has_return();
    if (s_detail_from_map) {
        lv_obj_t *back = lv_button_create(root);
        lv_obj_set_size(back, LV_PCT(100), OS_ROW_MIN);
        lv_obj_add_event_cb(back, return_map_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *l = lv_label_create(back);
        lv_label_set_text(l, T(T_RETURN_MAP));
        lv_obj_center(l);
    }

    s_detail_title = text(root, &aether_font_32, 0xffffff);
    lv_obj_set_width(s_detail_title, LV_PCT(100));
    lv_label_set_long_mode(s_detail_title, LV_LABEL_LONG_MODE_WRAP);
    lv_label_set_text(s_detail_title, "");
    s_detail_sub = text(root, &aether_font_20, C_DIM);
    lv_obj_set_width(s_detail_sub, LV_PCT(100));
    lv_label_set_long_mode(s_detail_sub, LV_LABEL_LONG_MODE_WRAP);
    lv_label_set_text(s_detail_sub, "");

    s_detail_grid = plain(root);
    lv_obj_set_size(s_detail_grid, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_detail_grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_row(s_detail_grid, 16, LV_PART_MAIN);
    lv_obj_set_flex_align(s_detail_grid, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);
    static const int CAPS[F_COUNT] = {T_AIRLINE, T_ALT, T_GNSS_ALT, T_SPEED, T_TRACK, T_VRATE,
                                      T_SQUAWK, T_SEL_ALT, T_FROM_YOU, T_POSITION, T_SIGNAL};
    for (int i = 0; i < F_COUNT; i++)
        s_detail_vals[i] = detail_field(s_detail_grid, CAPS[i], i >= F_DIST || i == F_AIRLINE);
    /* Under the airline's radio name, who it is: registered name and state. */
    s_detail_airline_sub = text(lv_obj_get_parent(s_detail_vals[F_AIRLINE]), &aether_font_20, C_DIM);
    lv_obj_set_width(s_detail_airline_sub, LV_PCT(100));
    lv_label_set_long_mode(s_detail_airline_sub, LV_LABEL_LONG_MODE_WRAP);
    lv_label_set_text(s_detail_airline_sub, "");

    s_detail_map = lv_button_create(root);
    lv_obj_set_size(s_detail_map, LV_PCT(100), OS_ROW_MIN);
    lv_obj_add_event_cb(s_detail_map, map_open, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(s_detail_map);
    lv_label_set_text(l, T(T_VIEW_MAP));
    lv_obj_center(l);

    detail_refresh();
    if (s_detail_tick) lv_timer_delete(s_detail_tick);
    s_detail_tick = lv_timer_create(detail_tick, 1000, NULL);
}

static void detail_destroy(void)
{
    if (s_detail_tick) { lv_timer_delete(s_detail_tick); s_detail_tick = NULL; }
    s_detail_root = s_detail_title = s_detail_sub = s_detail_grid = NULL;
    s_detail_map = NULL;
    s_detail_airline_sub = NULL;
    memset(s_detail_vals, 0, sizeof s_detail_vals);
}

static void push_detail(uint32_t icao)
{
    s_detail_icao = icao;
    os_view_t v = {.on_create = detail_create, .on_destroy = detail_destroy,
                   .on_back = s_map_origin ? detail_back : NULL};
    os_view_push(&v);
}

static void row_clicked(lv_event_t *e)
{
    const arow_t *r = lv_event_get_user_data(e);
    s_map_origin = false;
    os_haptic_tick();
    push_detail(r->icao);
}

/* ------------------------------------------------------------------ list */

static arow_t *row_find(uint32_t icao)
{
    for (size_t i = 0; i < ADSB_MAX; i++)
        if (s_rows[i].row && s_rows[i].icao == icao) return &s_rows[i];
    return NULL;
}

static void row_build(arow_t *r, lv_obj_t *parent)
{
    lv_obj_t *row = lv_obj_create(parent);
    r->row = row;
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(row, OS_ROW_MIN, LV_PART_MAIN);
    lv_obj_set_style_bg_color(row, lv_color_hex(C_CARD), LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(row, lv_color_hex(C_EDGE), LV_PART_MAIN);
    lv_obj_set_style_radius(row, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(row, 20, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(row, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_column(row, 16, LV_PART_MAIN);
    lv_obj_set_scrollable(row, false);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_add_event_cb(row, row_clicked, LV_EVENT_CLICKED, r);

    lv_obj_t *left = plain(row);
    lv_obj_set_size(left, 0, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(left, 1);
    lv_obj_set_flex_flow(left, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(left, 4, LV_PART_MAIN);
    r->title = text(left, &aether_font_26, 0xffffff);
    r->sub = text(left, &aether_font_20, C_DIM);
    lv_obj_set_width(r->title, LV_PCT(100));
    lv_obj_set_width(r->sub, LV_PCT(100));
    lv_label_set_long_mode(r->title, LV_LABEL_LONG_MODE_DOTS);
    lv_label_set_long_mode(r->sub, LV_LABEL_LONG_MODE_DOTS);

    lv_obj_t *right = plain(row);
    lv_obj_set_size(right, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(right, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_row(right, 4, LV_PART_MAIN);
    r->alt = text(right, &aether_font_26, C_TEXT);
    r->where = text(right, &aether_font_20, C_DIM);
}

static void row_paint(arow_t *r, const adsb_aircraft_t *a, bool ref, double rlat, double rlon,
                      uint32_t now)
{
    char buf[96], b2[32];
    ident(a, buf, sizeof buf);
    set_text(r->title, buf);
    lv_obj_set_style_text_color(r->title, lv_color_hex(a->callsign[0] ? 0xffffff : 0xb3becb),
                                LV_PART_MAIN);

    /* The airline first when the callsign names one, as the mockup of
     * 2026-10-26 has it: its radiotelephony name ("IBEREXPRES"), or its
     * registered name when it has none. Otherwise the state of registry. */
    const char *cc = adsb_country(a->icao);
    svc_adsb_info_t info;
    const bool db = svc_adsb_lookup(a->icao, &info);
    adsb_operator_t op;
    size_t k = 0;
    buf[0] = '\0';
    if (a->callsign[0] && svc_adsb_operator(a->callsign, &op)) {
        k = (size_t)snprintf(buf, sizeof buf, "%s", op.radio[0] ? op.radio : op.name);
    } else {
        if (!a->callsign[0]) k = (size_t)snprintf(buf, sizeof buf, "%s", T(T_NO_CALLSIGN));
        if (cc) k += (size_t)snprintf(buf + k, sizeof buf - k, "%s%s", k ? " \xC2\xB7 " : "", cc);
    }
    if (db && info.type[0] && k < sizeof buf)
        k += (size_t)snprintf(buf + k, sizeof buf - k, " \xC2\xB7 %s", info.type);
    if (db && info.reg[0] && k < sizeof buf)
        snprintf(buf + k, sizeof buf - k, " \xC2\xB7 %s", info.reg);
    set_text(r->sub, buf);

    fmt_alt(buf, sizeof buf, a);
    if (a->has_alt && a->has_vrate && !a->on_ground && (a->vrate_fpm > 256 || a->vrate_fpm < -256)) {
        const size_t n = strlen(buf);
        snprintf(buf + n, sizeof buf - n, " %s", a->vrate_fpm > 0 ? LV_SYMBOL_UP : LV_SYMBOL_DOWN);
    }
    set_text(r->alt, buf);
    lv_obj_set_style_text_color(r->alt, lv_color_hex(alt_colour(a)), LV_PART_MAIN);

    if (a->has_pos && ref) {
        const double d = adsb_distance_m(rlat, rlon, a->lat, a->lon);
        fmt_km(b2, sizeof b2, d);
        if (a->has_speed) snprintf(buf, sizeof buf, "%s %s \xC2\xB7 %.0f kt", b2,
                                   compass8(adsb_bearing_deg(rlat, rlon, a->lat, a->lon)), a->speed_kt);
        else snprintf(buf, sizeof buf, "%s %s", b2, compass8(adsb_bearing_deg(rlat, rlon, a->lat, a->lon)));
    } else if (!a->has_pos) {
        snprintf(buf, sizeof buf, "%s", T(T_NO_POS));
    } else if (a->has_speed) {
        snprintf(buf, sizeof buf, "%.0f kt", a->speed_kt);
    } else {
        snprintf(buf, sizeof buf, T(T_AGO_FMT), (unsigned long)((now - a->last_ms) / 1000u));
    }
    set_text(r->where, buf);
    lv_obj_set_style_text_color(r->where, lv_color_hex(a->has_pos ? C_DIM : C_AMBER), LV_PART_MAIN);

    /* An emergency squawk is the one thing on this screen worth shouting. */
    const bool e = (a->squawk[0] && emergency_squawk(a->squawk)) || a->emergency;
    lv_obj_set_style_border_color(r->row, lv_color_hex(e ? C_RED : C_EDGE), LV_PART_MAIN);
    lv_obj_set_style_border_width(r->row, e ? 3 : 1, LV_PART_MAIN);
}

/* Nearest first; then those without a position, most recently heard first. */
static double sort_key(const adsb_aircraft_t *a, bool ref, double rlat, double rlon, uint32_t now)
{
    if (a->has_pos && ref) return adsb_distance_m(rlat, rlon, a->lat, a->lon);
    if (a->has_pos) return 1e7;
    return 2e7 + (double)(now - a->last_ms);
}

static void empty_show(bool show)
{
    if (show && !s_empty) {
        s_empty = os_empty(s_list, T(T_EMPTY_TITLE), T(T_EMPTY_HINT));
        lv_obj_set_style_pad_top(s_empty, 32, LV_PART_MAIN);
        lv_obj_set_style_text_align(s_empty, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    } else if (!show && s_empty) {
        lv_obj_delete(s_empty);
        s_empty = NULL;
    }
}

static void sync_list(bool ref, double rlat, double rlon, uint32_t now)
{
    const adsb_table_t *t = svc_adsb_table();
    const size_t n = t ? t->n : 0;
    empty_show(svc_adsb_state() == SVC_ADSB_LISTENING && n == 0);
    for (size_t i = 0; i < ADSB_MAX; i++) s_rows[i].live = false;

    /* Order first, so the rows can be moved into it. */
    size_t order[ADSB_MAX];
    for (size_t i = 0; i < n; i++) order[i] = i;
    for (size_t i = 1; i < n; i++) {
        size_t j = i, v = order[i];
        const double kv = sort_key(&t->e[v], ref, rlat, rlon, now);
        while (j > 0 && sort_key(&t->e[order[j - 1]], ref, rlat, rlon, now) > kv) {
            order[j] = order[j - 1];
            j--;
        }
        order[j] = v;
    }

    int32_t keep = lv_obj_get_scroll_y(s_list);
    for (size_t pos = 0; pos < n; pos++) {
        const adsb_aircraft_t *a = &t->e[order[pos]];
        arow_t *r = row_find(a->icao);
        if (!r) {
            for (size_t j = 0; j < ADSB_MAX; j++) if (!s_rows[j].row) { r = &s_rows[j]; break; }
            if (!r) continue;
            memset(r, 0, sizeof *r);
            r->icao = a->icao;
            row_build(r, s_list);
        }
        r->live = true;
        row_paint(r, a, ref, rlat, rlon, now);
        const uint32_t want = (uint32_t)pos + (s_empty ? 1u : 0u);
        if ((uint32_t)lv_obj_get_index(r->row) != want) lv_obj_move_to_index(r->row, (int32_t)want);
    }
    for (size_t i = 0; i < ADSB_MAX; i++) {
        if (!s_rows[i].row || s_rows[i].live) continue;
        lv_obj_delete(s_rows[i].row);
        memset(&s_rows[i], 0, sizeof s_rows[i]);
    }
    lv_obj_update_layout(s_list);
    lv_obj_scroll_to_y(s_list, keep, LV_ANIM_OFF);
}

/* ----------------------------------------------------------------- radar */

static void radar_draw(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    const int32_t w = lv_area_get_width(&a), h = lv_area_get_height(&a);
    const int32_t cx = a.x1 + w / 2, cy = a.y1 + h / 2;
    const int32_t R = (w < h ? w : h) / 2 - 24;
    if (R < 40) return;

    double rlat, rlon;
    if (!svc_adsb_reference(&rlat, &rlon)) return;

    lv_draw_arc_dsc_t ring;
    lv_draw_arc_dsc_init(&ring);
    ring.center.x = cx; ring.center.y = cy;
    ring.color = lv_color_hex(0x2a3d55); ring.width = 2;
    ring.start_angle = 0; ring.end_angle = 360;
    lv_draw_label_dsc_t lab;
    lv_draw_label_dsc_init(&lab);
    lab.font = &aether_font_16;
    lab.color = lv_color_hex(0x6b7f96);
    static const double frac[3] = {0.25, 0.5, 1.0};
    for (int i = 0; i < 3; i++) {
        ring.radius = (uint16_t)(R * frac[i]);
        lv_draw_arc(layer, &ring);
        char t[16];
        snprintf(t, sizeof t, "%g km", s_range_km * frac[i]);
        localise(t);
        lab.text = t;
        lab.text_local = 1;
        const lv_area_t la = {cx + 4, cy - (int32_t)(R * frac[i]) + 2, cx + 140,
                              cy - (int32_t)(R * frac[i]) + 24};
        lv_draw_label(layer, &lab, &la);
    }
    lab.text = "N";
    lab.color = lv_color_hex(C_DIM);
    lab.font = &aether_font_20;
    const lv_area_t na = {cx - 8, a.y1 + 0, cx + 12, a.y1 + 22};
    lv_draw_label(layer, &lab, &na);

    lv_draw_rect_dsc_t me;
    lv_draw_rect_dsc_init(&me);
    me.bg_color = lv_color_hex(0x4a90ff);
    me.radius = LV_RADIUS_CIRCLE;
    const lv_area_t ma = {cx - 7, cy - 7, cx + 7, cy + 7};
    lv_draw_rect(layer, &me, &ma);

    const adsb_table_t *t = svc_adsb_table();
    if (!t) return;
    const double scale = R / (s_range_km * 1000.0);
    for (size_t i = 0; i < t->n; i++) {
        const adsb_aircraft_t *ac = &t->e[i];
        if (!ac->has_pos) continue;
        const double d = adsb_distance_m(rlat, rlon, ac->lat, ac->lon);
        if (d > s_range_km * 1000.0) continue;
        const double b = adsb_bearing_deg(rlat, rlon, ac->lat, ac->lon) * M_PI / 180.0;
        const int32_t px = cx + (int32_t)lround(sin(b) * d * scale);
        const int32_t py = cy - (int32_t)lround(cos(b) * d * scale);
        const uint32_t col = alt_colour(ac);

        /* The track trail first, so the marker sits on its own line. */
        adsb_point_t pts[ADSB_TRACK_POINTS];
        const size_t np = adsb_track_read(ac, pts, ADSB_TRACK_POINTS);
        lv_draw_line_dsc_t line;
        lv_draw_line_dsc_init(&line);
        line.color = lv_color_hex(col); line.width = 2; line.opa = LV_OPA_50;
        for (size_t k = 1; k < np; k++) {
            double p[2][2];
            for (int q = 0; q < 2; q++) {
                const adsb_point_t *pt = &pts[k - 1 + (size_t)q];
                const double dd = adsb_distance_m(rlat, rlon, pt->lat, pt->lon);
                const double bb = adsb_bearing_deg(rlat, rlon, pt->lat, pt->lon) * M_PI / 180.0;
                p[q][0] = cx + sin(bb) * dd * scale;
                p[q][1] = cy - cos(bb) * dd * scale;
            }
            line.p1.x = (float)p[0][0]; line.p1.y = (float)p[0][1];
            line.p2.x = (float)p[1][0]; line.p2.y = (float)p[1][1];
            lv_draw_line(layer, &line);
        }

        /* An arrowhead with a notched tail, so the nose cannot be mistaken
         * for a side: a plain triangle this small reads the same three ways. */
        const double hdg = (ac->has_track ? ac->track_deg : 0.0) * M_PI / 180.0;
        static const double DART[2][3][2] = {{{0, -18}, {10, 12}, {0, 5}},
                                             {{0, -18}, {-10, 12}, {0, 5}}};
        lv_draw_triangle_dsc_t tri;
        lv_draw_triangle_dsc_init(&tri);
        tri.color = lv_color_hex(col);
        tri.opa = LV_OPA_COVER;
        for (int half = 0; half < 2; half++) {
            for (int k = 0; k < 3; k++) {
                const double x = DART[half][k][0], y = DART[half][k][1];
                tri.p[k].x = (int32_t)lround(px + x * cos(hdg) - y * sin(hdg));
                tri.p[k].y = (int32_t)lround(py + x * sin(hdg) + y * cos(hdg));
            }
            lv_draw_triangle(layer, &tri);
        }

        char name[16], alt[16];
        ident(ac, name, sizeof name);
        if (ac->has_alt && !ac->on_ground) snprintf(alt, sizeof alt, "%03d", (int)((ac->alt_ft + 50) / 100));
        else alt[0] = '\0';
        lv_draw_label_dsc_t nl;
        lv_draw_label_dsc_init(&nl);
        nl.font = &aether_font_20;
        nl.color = lv_color_hex(col);
        nl.text = name;
        nl.text_local = 1;
        int32_t lx = px + 18;
        if (lx + 120 > a.x2) lx = px - 18 - 120;
        const lv_area_t la = {lx, py - 22, lx + 120, py};
        lv_draw_label(layer, &nl, &la);
        if (alt[0]) {
            nl.text = alt;
            nl.font = &aether_font_16;
            nl.color = lv_color_hex(C_DIM);
            const lv_area_t lb = {lx, py, lx + 120, py + 20};
            lv_draw_label(layer, &nl, &lb);
        }
    }
}

static void range_cb(lv_event_t *e)
{
    s_range_km = (int)(intptr_t)lv_event_get_user_data(e);
    for (uint32_t i = 0; s_range_box && i < lv_obj_get_child_count(s_range_box); i++) {
        lv_obj_t *c = lv_obj_get_child(s_range_box, (int32_t)i);
        chip_paint(c, (int)(intptr_t)lv_obj_get_user_data(c) == s_range_km);
    }
    if (s_radar) lv_obj_invalidate(s_radar);
}

static void gnss_on_cb(lv_event_t *e)
{
    (void)e;
    /* The person tapped a button that says so: the one place an app may. */
    svc_gnss_set_enabled(true);
    if (!s_gnss_held) { svc_gnss_acquire(); s_gnss_held = true; }
}

/* ----------------------------------------------------------- state banner */

static void start_cb(lv_event_t *e)
{
    (void)e;
    os_haptic_tick();
    if (svc_adsb_running()) svc_adsb_stop();
    else svc_adsb_start();
}

static void tab_cb(lv_event_t *e)
{
    s_show_radar = (bool)(intptr_t)lv_event_get_user_data(e);
    chip_paint(s_tab_list, !s_show_radar);
    chip_paint(s_tab_radar, s_show_radar);
    if (!s_wide) {
        lv_obj_set_hidden(s_list, s_show_radar);
        lv_obj_set_hidden(s_radar_box, !s_show_radar);
    }
}

static void refresh(void)
{
    if (!s_root) return;
    const uint32_t now = (uint32_t)lv_tick_get();
    svc_adsb_poll(now);
    const adsb_table_t *t = svc_adsb_table();
    const svc_adsb_state_t st = svc_adsb_state();

    double rlat = 0, rlon = 0;
    const bool ref = svc_adsb_reference(&rlat, &rlon);
    size_t located = 0;
    const size_t total = t ? t->n : 0;
    for (size_t i = 0; i < total; i++) if (t->e[i].has_pos) located++;
    svc_adsb_stats_t stats;
    svc_adsb_stats(&stats);
    char buf[160];
    if (s_inline) {
        /* On its side the counters are one line in the header: the height is
         * the radar's. */
        snprintf(buf, sizeof buf, "%s %u \xC2\xB7 %s %u \xC2\xB7 %s %lu", T(T_AIRCRAFT),
                 (unsigned)total, T(T_WITH_POS), (unsigned)located, T(T_FRAMES_MIN),
                 (unsigned long)stats.frames_min);
        set_text(s_inline, buf);
    } else {
        snprintf(buf, sizeof buf, "%u", (unsigned)total);
        set_text(s_n_air, buf);
        snprintf(buf, sizeof buf, "%u", (unsigned)located);
        set_text(s_n_pos, buf);
        snprintf(buf, sizeof buf, "%lu", (unsigned long)stats.frames_min);
        set_text(s_n_rate, buf);
    }

    /* The banner says what the receiver is doing and offers the one thing
     * that can change it. */
    const bool on = st != SVC_ADSB_OFF;
    set_text(s_state_btn_label, T(on ? T_STOP : T_START));
    lv_obj_set_style_bg_color(s_state_btn, lv_color_hex(on ? 0x30363d : C_ACCENT), LV_PART_MAIN);
    const char *msg  = st == SVC_ADSB_OFF  ? T(T_OFF_HINT)
                    : st == SVC_ADSB_BUSY ? T(T_BUSY)
                    : os_radio_on(OS_RADIO_MESH) ? T(T_MESH_PAUSED) : "";
    /* ON ITS SIDE, WHILE LISTENING, THE NOTE IS TWO WORDS IN THE HEADER.
     * Height is what landscape lacks, and a full line of "Meshtastic is
     * paused..." took it from the radar for as long as the receiver ran. The
     * sentences that matter before you tap (off, busy) keep their line. */
    const bool compact = s_wide && st == SVC_ADSB_LISTENING;
    if (s_state_short) {
        lv_obj_set_hidden(s_state_short, !(compact && msg[0]));
        msg = compact ? "" : msg;
    }
    set_text(s_state_text, msg);
    lv_obj_set_hidden(s_state_text, msg[0] == '\0');
    if (s_wide) lv_obj_set_hidden(s_state, msg[0] == '\0');
    lv_obj_set_style_text_color(s_state_text, lv_color_hex(st == SVC_ADSB_LISTENING ? C_AMBER :
                                                           st == SVC_ADSB_BUSY ? C_RED : C_DIM),
                                LV_PART_MAIN);

    sync_list(ref, rlat, rlon, now);

    if (s_radar_note) {
        lv_obj_set_hidden(s_radar_note, ref);
        lv_obj_set_hidden(s_radar, !ref);
    }
    if (s_radar) lv_obj_invalidate(s_radar);
}

static void tick_cb(lv_timer_t *t) { (void)t; refresh(); }

/* ----------------------------------------------------------------- build */

static lv_obj_t *stat_box(lv_obj_t *parent, int caption)
{
    lv_obj_t *s = lv_obj_create(parent);
    lv_obj_set_size(s, 0, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(s, 1);
    lv_obj_set_style_bg_color(s, lv_color_hex(0x161e28), LV_PART_MAIN);
    lv_obj_set_style_border_width(s, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s, 4, LV_PART_MAIN);
    lv_obj_set_flex_flow(s, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(s, false);
    lv_obj_set_clickable(s, false);
    lv_obj_t *c = text(s, &aether_font_20, 0x94a5b8);
    lv_label_set_text(c, T(caption));
    lv_obj_set_width(c, LV_PCT(100));
    lv_label_set_long_mode(c, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_t *v = text(s, &aether_font_32, C_TEXT);
    lv_label_set_text(v, "0");
    return v;
}

static void build_radar(lv_obj_t *parent)
{
    s_radar_box = plain(parent);
    lv_obj_set_flex_flow(s_radar_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_radar_box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(s_radar_box, 16, LV_PART_MAIN);

    s_radar = plain(s_radar_box);
    lv_obj_set_width(s_radar, LV_PCT(100));
    lv_obj_set_flex_grow(s_radar, 1);
    lv_obj_add_event_cb(s_radar, radar_draw, LV_EVENT_DRAW_MAIN, NULL);

    s_radar_note = plain(s_radar_box);
    lv_obj_set_width(s_radar_note, LV_PCT(100));
    lv_obj_set_flex_grow(s_radar_note, 1);
    lv_obj_set_flex_flow(s_radar_note, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_radar_note, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(s_radar_note, 24, LV_PART_MAIN);
    lv_obj_t *nt = text(s_radar_note, &aether_font_26, C_DIM);
    lv_obj_set_width(nt, LV_PCT(90));
    lv_label_set_long_mode(nt, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(nt, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_label_set_text(nt, T(T_NO_REF));
    if (!svc_gnss_enabled()) {
        lv_obj_t *b = lv_button_create(s_radar_note);
        lv_obj_set_size(b, LV_PCT(80), OS_ROW_MIN);
        lv_obj_add_event_cb(b, gnss_on_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, T(T_GNSS_ON));
        lv_obj_center(l);
    }

    s_range_box = plain(s_radar_box);
    lv_obj_set_size(s_range_box, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_range_box, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(s_range_box, OS_CHIP_GAP, LV_PART_MAIN);
    static const int RANGES[3] = {25, 50, 100};
    for (int i = 0; i < 3; i++) {
        char t[16];
        snprintf(t, sizeof t, "%d km", RANGES[i]);
        lv_obj_t *c = chip(s_range_box, t, range_cb, (void *)(intptr_t)RANGES[i]);
        lv_obj_set_user_data(c, (void *)(intptr_t)RANGES[i]);
        chip_paint(c, RANGES[i] == s_range_km);
    }
}

static void build_face(lv_obj_t *root)
{
    s_wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, s_wide ? 12 : 16, LV_PART_MAIN);

    /* Title, antenna and the switch. */
    s_header = plain(root);
    lv_obj_set_size(s_header, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_header, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(s_header, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_header, OS_CHIP_GAP, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_header, 12, LV_PART_MAIN);
    lv_obj_t *title = text(s_header, &aether_font_32, C_TEXT);
    lv_label_set_text(title, T(T_NAME));
    if (s_wide) {
        s_inline = text(s_header, &aether_font_20, C_DIM);
        lv_label_set_text(s_inline, "");
    }
    lv_obj_t *grow = plain(s_header);
    lv_obj_set_size(grow, 0, 1);
    lv_obj_set_flex_grow(grow, 1);

    /* The receiver: the button that switches it, and what it is doing. On its
     * side the button joins the header as a chip and the note is one line. */
    if (s_wide) {
        s_state_short = text(s_header, &aether_font_20, C_AMBER);
        lv_label_set_text(s_state_short, T(T_MESH_PAUSED_SHORT));
        lv_obj_set_hidden(s_state_short, true);
        s_state_btn = chip(s_header, "", start_cb, NULL);
        s_state_btn_label = lv_obj_get_child(s_state_btn, 0);
        s_state = plain(root);
        lv_obj_set_size(s_state, LV_PCT(100), LV_SIZE_CONTENT);
    } else {
        s_state = plain(root);
        lv_obj_set_size(s_state, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(s_state, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(s_state, 12, LV_PART_MAIN);
        s_state_btn = lv_button_create(s_state);
        lv_obj_set_size(s_state_btn, LV_PCT(100), OS_ROW_MIN);
        lv_obj_add_event_cb(s_state_btn, start_cb, LV_EVENT_CLICKED, NULL);
        s_state_btn_label = lv_label_create(s_state_btn);
        lv_label_set_text(s_state_btn_label, "");
        lv_obj_center(s_state_btn_label);
    }
    s_state_text = text(s_state, &aether_font_20, C_DIM);
    lv_obj_set_width(s_state_text, LV_PCT(100));
    lv_label_set_long_mode(s_state_text, LV_LABEL_LONG_MODE_WRAP);
    lv_label_set_text(s_state_text, "");

    /* Counters, upright. */
    if (!s_wide) {
        s_stats = plain(root);
        lv_obj_set_size(s_stats, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(s_stats, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(s_stats, 16, LV_PART_MAIN);
        s_n_air = stat_box(s_stats, T_AIRCRAFT);
        s_n_pos = stat_box(s_stats, T_WITH_POS);
        s_n_rate = stat_box(s_stats, T_FRAMES_MIN);
    }

    /* List and radar: tabs upright, side by side on its side. */
    if (!s_wide) {
        s_tabs = plain(root);
        lv_obj_set_size(s_tabs, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(s_tabs, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(s_tabs, OS_CHIP_GAP, LV_PART_MAIN);
        s_tab_list = chip(s_tabs, T(T_LIST), tab_cb, (void *)(intptr_t)0);
        s_tab_radar = chip(s_tabs, T(T_RADAR), tab_cb, (void *)(intptr_t)1);
    }

    s_body = plain(root);
    lv_obj_set_width(s_body, LV_PCT(100));
    lv_obj_set_flex_grow(s_body, 1);
    lv_obj_set_flex_flow(s_body, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(s_body, 24, LV_PART_MAIN);

    build_radar(s_body);
    s_list = lv_obj_create(s_body);
    lv_obj_set_style_bg_opa(s_list, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_list, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_list, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_list, 12, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    os_corner_list_end(s_list, 0);

    if (s_wide) {
        lv_obj_set_size(s_radar_box, LV_PCT(44), LV_PCT(100));
        lv_obj_set_size(s_list, 0, LV_PCT(100));
        lv_obj_set_flex_grow(s_list, 1);
    } else {
        lv_obj_set_size(s_radar_box, LV_PCT(100), LV_PCT(100));
        lv_obj_set_size(s_list, LV_PCT(100), LV_PCT(100));
        chip_paint(s_tab_list, !s_show_radar);
        chip_paint(s_tab_radar, s_show_radar);
        lv_obj_set_hidden(s_list, s_show_radar);
        lv_obj_set_hidden(s_radar_box, !s_show_radar);
    }

    memset(s_rows, 0, sizeof s_rows);
    s_empty = NULL;
    refresh();
}

static void on_resize(lv_event_t *e)
{
    (void)e;
    const bool wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    if (wide == s_wide || !s_root) return;
    lv_obj_clean(s_root);
    s_tabs = s_tab_list = s_tab_radar = NULL;
    s_n_air = s_n_pos = s_n_rate = s_inline = s_stats = s_state_short = NULL;
    build_face(s_root);
}

static void on_create(lv_obj_t *root)
{
    /* Watched, like Remote ID: the screen stays on while it is open. */
    os_power_wake_lock();
    s_root = root;
    if (svc_gnss_enabled()) { svc_gnss_acquire(); s_gnss_held = true; }
    build_face(root);
    lv_obj_add_event_cb(root, on_resize, LV_EVENT_SIZE_CHANGED, NULL);
    if (s_tick) lv_timer_delete(s_tick);
    s_tick = lv_timer_create(tick_cb, 1000, NULL);
}

static void on_destroy(void)
{
    os_power_wake_unlock();
    if (s_tick) { lv_timer_delete(s_tick); s_tick = NULL; }
    if (s_gnss_held) { svc_gnss_release(); s_gnss_held = false; }
    detail_destroy();
    memset(s_rows, 0, sizeof s_rows);
    s_root = s_header = s_stats = s_body = s_list = s_radar_box = s_radar = NULL;
    s_n_air = s_n_pos = s_n_rate = s_inline = NULL;
    s_state = s_state_text = s_state_btn = s_state_btn_label = s_state_short = NULL;
    s_tabs = s_tab_list = s_tab_radar = NULL;
    s_range_box = s_radar_note = s_empty = NULL;
}

static void on_resume(void) { refresh(); }

static bool adsb_present(void) { return svc_adsb_available(); }

static const os_app_t ADSB_APP = {
    .id         = "adsb",
    .name       = adsb_name,
    .icon       = AETHER_SYM_ADSB,
    .color      = 0x0a84ff,
    .present    = adsb_present,
    .wants_gps  = true,
    .on_create  = on_create,
    .on_destroy = on_destroy,
    .on_resume  = on_resume,
};

/* The map's card asks for this: open the aircraft's detail. */
static void show_detail(uint32_t icao)
{
    os_app_open("adsb");
    if (strcmp(os_app_current(), "adsb") != 0) return;
    s_map_origin = true;
    push_detail(icao);
}

void app_adsb_register(void)
{
    os_app_register(&ADSB_APP);
    app_maps_set_adsb_handler(show_detail);
    /* The table keeps up while neither this app nor the map is open. */
    os_core_add_tick(svc_adsb_tick, "adsb");
}
