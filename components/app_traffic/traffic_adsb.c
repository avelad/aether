/*
 * The ADS-B side of Air traffic: aircraft on 1090 MHz, heard by the LR2021.
 *
 * The receiver is svc_adsb's (svc_adsb.h says why), switched by svc_air's
 * choice; this file turns its table into the app's list items and owns the
 * aircraft's detail.
 *
 * What Mode S does NOT say is not invented here: an aircraft that has sent
 * only its address and altitude reads "no position", and the registration and
 * type appear only when the owner has put a database on the card.
 */
#include "traffic_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lvgl.h"

#include "aether_font.h"
#include "adsb.h"
#include "app_maps.h"
#include "esp_attr.h"
#include "os_core.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_metrics.h"
#include "svc_adsb.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#include "app_traffic_i18n_A.inc"

static const char *T(int id)
{
    const char *s = A_STR[os_i18n_lang()][id];
    return s ? s : A_STR[OS_LANG_EN][id];
}

/* --------------------------------------------------------------- palette */

#define C_TEXT   0xe6edf3
#define C_DIM    0x98a5b4
#define C_CARD   0x161b22
#define C_EDGE   0x29323e
#define C_ACCENT 0x1f6feb
#define C_AMBER  0xf0b849
#define C_RED    0xff7b72

/* ------------------------------------------------------------- formatting */

static char dec_sep(void)
{
    return os_i18n_lang() == OS_LANG_EN ? '.' : ',';
}

static void localise(char *s)
{
    if (dec_sep() == '.') {
        return;
    }
    for (; *s; s++) {
        if (*s == '.') {
            *s = dec_sep();
        }
    }
}

/* Thousands with a no-break space: "37 350 ft" reads the same way in all six
 * languages, where a comma or a period would mean opposite things. U+00A0,
 * not the thinner U+202F: the UI faces carry Latin-1 and not the latter. */
static void fmt_grouped(char *out, size_t cap, int32_t v, const char *unit)
{
    const int32_t a = v < 0 ? -v : v;
    if (a >= 1000) {
        snprintf(out, cap, "%s%d\xC2\xA0%03d %s", v < 0 ? "-" : "", (int)(a / 1000), (int)(a % 1000), unit);
    } else {
        snprintf(out, cap, "%d %s", (int)v, unit);
    }
}

static int32_t ft_to_m(int32_t ft)
{
    return (int32_t)lround(ft * 0.3048);
}

/* Feet, which is what the aircraft says and the controller hears, and the
 * metres most people here think in beside them. */
static void fmt_ft_m(char *out, size_t cap, int32_t ft)
{
    char f[24];
    char m[24];
    fmt_grouped(f, sizeof f, ft, "ft");
    fmt_grouped(m, sizeof m, ft_to_m(ft), "m");
    snprintf(out, cap, "%s \xC2\xB7 %s", f, m);
}

static void fmt_alt(char *out, size_t cap, const adsb_aircraft_t *a, bool compact)
{
    if (a->on_ground) {
        snprintf(out, cap, "%s", T(T_GROUND));
        return;
    }
    if (!a->has_alt) {
        snprintf(out, cap, "%s", compact ? "" : "\xE2\x80\x94");
        return;
    }
    /* Use a flight level from 18,000 ft. The detail also shows metres. */
    if (a->alt_ft >= 18000) {
        const int level = (int)((a->alt_ft + 50) / 100);
        if (compact) {
            snprintf(out, cap, "FL%03d", level);
            return;
        }
        char m[24];
        fmt_grouped(m, sizeof m, ft_to_m(a->alt_ft), "m");
        snprintf(out, cap, "FL%03d \xC2\xB7 %s", level, m);
    } else if (compact) {
        fmt_grouped(out, cap, a->alt_ft, "ft");
    } else {
        fmt_ft_m(out, cap, a->alt_ft);
    }
}

static void fmt_km(char *out, size_t cap, double m)
{
    if (m < 10000) {
        snprintf(out, cap, "%.1f km", m / 1000.0);
    } else {
        snprintf(out, cap, "%.0f km", m / 1000.0);
    }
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
    if (a->callsign[0]) {
        snprintf(out, cap, "%s", a->callsign);
    } else {
        snprintf(out, cap, "%06lX", (unsigned long)a->icao);
    }
}

static bool emergency_squawk(const char *sq)
{
    return !strcmp(sq, "7500") || !strcmp(sq, "7600") || !strcmp(sq, "7700");
}

/* ------------------------------------------------------------------ state */

static uint32_t s_detail_icao;
static bool s_map_origin;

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
    if (strcmp(lv_label_get_text(l), s) != 0) {
        lv_label_set_text(l, s);
    }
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

static bool detail_back(void)
{
    return s_map_origin && app_maps_return();
}
static void return_map_cb(lv_event_t *e)
{
    (void)e;
    detail_back();
}

static void map_open(lv_event_t *e)
{
    (void)e;
    os_haptic_tick();
    app_maps_focus_adsb(s_detail_icao, s_map_lat, s_map_lon);
    os_app_open("maps");
}

enum {
    F_AIRLINE,
    F_ALT,
    F_GNSS,
    F_SPEED,
    F_TRACK,
    F_VRATE,
    F_SQUAWK,
    F_SEL,
    F_DIST,
    F_POS,
    F_SIGNAL,
    F_COUNT
};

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
    if (!l) {
        return;
    }
    lv_obj_t *cell = lv_obj_get_parent(l);
    lv_obj_set_hidden(cell, v == NULL);
    if (!v) {
        return;
    }
    set_text(l, v);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), LV_PART_MAIN);
}

/* Who it is: address, state of registry, then what the card knows. */
static void identity_text(const adsb_aircraft_t *a, char *buf, size_t size)
{
    const char *cc = adsb_country(a->icao);
    int k = snprintf(buf, size, "ICAO %06lX", (unsigned long)a->icao);
    if (cc) {
        k += snprintf(buf + k, size - (size_t)k, " \xC2\xB7 %s", cc);
    }
    if (a->category && (size_t)k < size) {
        k += snprintf(
            buf + k, size - (size_t)k, " \xC2\xB7 %X%u", a->category >> 4, (unsigned)(a->category & 15));
    }
    svc_adsb_info_t info;
    if (svc_adsb_lookup(a->icao, &info) && (size_t)k < size) {
        if (info.reg[0]) {
            k += snprintf(buf + k, size - (size_t)k, "\n%s", info.reg);
        }
        if (info.type[0] && (size_t)k < size) {
            k += snprintf(buf + k, size - (size_t)k, " \xC2\xB7 %s", info.type);
        }
        if (info.desc[0] && (size_t)k < size) {
            snprintf(buf + k, size - (size_t)k, " \xC2\xB7 %s", info.desc);
        }
    }
}

static void airline_cell(const adsb_aircraft_t *a, char *buf, size_t size)
{
    adsb_operator_t op;
    if (a->callsign[0] && svc_adsb_operator(a->callsign, &op)) {
        detail_cell(F_AIRLINE, op.radio[0] ? op.radio : op.name, C_TEXT);
        snprintf(buf, size, "%s%s%s", op.radio[0] ? op.name : "",
            op.radio[0] && op.country[0] ? " \xC2\xB7 " : "", op.country);
        set_text(s_detail_airline_sub, buf);
        lv_obj_set_hidden(s_detail_airline_sub, buf[0] == '\0');
    } else {
        detail_cell(F_AIRLINE, NULL, 0);
    }
}

/* Speed, track, vertical rate, squawk and selected altitude. */
static void motion_cells(const adsb_aircraft_t *a, char *buf, size_t size)
{
    if (a->has_speed) {
        snprintf(buf, size, "%.0f kt \xC2\xB7 %.0f km/h%s", a->speed_kt, a->speed_kt * 1.852,
            a->speed_is_air ? " (TAS)" : "");
        detail_cell(F_SPEED, buf, C_TEXT);
    } else {
        detail_cell(F_SPEED, NULL, 0);
    }
    if (a->has_track) {
        snprintf(buf, size, "%03.0f\xC2\xB0 %s", a->track_deg, compass8(a->track_deg));
        detail_cell(F_TRACK, buf, C_TEXT);
    } else {
        detail_cell(F_TRACK, NULL, 0);
    }
    if (a->has_vrate) {
        snprintf(buf, size, "%+d ft/min \xC2\xB7 %+.1f m/s", (int)a->vrate_fpm, a->vrate_fpm * 0.3048 / 60.0);
        localise(buf);
        uint32_t color;
        if (a->vrate_fpm > 256) {
            color = 0x7ee2a0;
        } else if (a->vrate_fpm < -256) {
            color = C_AMBER;
        } else {
            color = C_TEXT;
        }
        detail_cell(F_VRATE, buf, color);
    } else {
        detail_cell(F_VRATE, NULL, 0);
    }
    if (a->squawk[0]) {
        const bool e = emergency_squawk(a->squawk) || a->emergency;
        detail_cell(F_SQUAWK, a->squawk, e ? C_RED : C_TEXT);
    } else {
        detail_cell(F_SQUAWK, NULL, 0);
    }
    if (a->has_sel_alt) {
        fmt_ft_m(buf, size, a->sel_alt_ft);
        detail_cell(F_SEL, buf, C_TEXT);
    } else {
        detail_cell(F_SEL, NULL, 0);
    }
}

/* Range and bearing from here, then the coordinates. */
static void position_cells(const adsb_aircraft_t *a, char *buf, size_t size)
{
    char b2[48];
    double rlat;
    double rlon;
    if (a->has_pos && svc_adsb_reference(&rlat, &rlon)) {
        const double d = adsb_distance_m(rlat, rlon, a->lat, a->lon);
        const double b = adsb_bearing_deg(rlat, rlon, a->lat, a->lon);
        fmt_km(b2, sizeof b2, d);
        snprintf(buf, size, "%s \xC2\xB7 %03.0f\xC2\xB0 %s", b2, b, compass8(b));
        detail_cell(F_DIST, buf, C_TEXT);
    } else {
        detail_cell(F_DIST, NULL, 0);
    }
    if (a->has_pos) {
        snprintf(buf, size, "%.4f, %.4f", a->lat, a->lon);
        if (dec_sep() != '.') {
            /* Two numbers with decimal commas need a different separator. */
            snprintf(buf, size, "%.4f; %.4f", a->lat, a->lon);
            localise(buf);
        }
        detail_cell(F_POS, buf, C_TEXT);
    } else {
        detail_cell(F_POS, T(T_NO_POS), C_AMBER);
    }
}

static void detail_refresh(void)
{
    if (!s_detail_root) {
        return;
    }
    svc_adsb_poll(0);
    const adsb_aircraft_t *a = detail_find();
    if (!a) {
        set_text(s_detail_sub, T(T_GONE));
        lv_obj_set_hidden(s_detail_grid, true);
        if (s_detail_map) {
            lv_obj_set_hidden(s_detail_map, true);
        }
        return;
    }
    lv_obj_set_hidden(s_detail_grid, false);
    char buf[128];

    ident(a, buf, sizeof buf);
    set_text(s_detail_title, buf);

    identity_text(a, buf, sizeof buf);
    set_text(s_detail_sub, buf);

    airline_cell(a, buf, sizeof buf);

    fmt_alt(buf, sizeof buf, a, false);
    detail_cell(F_ALT, buf, air_mark_adsb_colour(a));
    if (a->has_gnss_alt) {
        fmt_ft_m(buf, sizeof buf, a->gnss_alt_ft);
        detail_cell(F_GNSS, buf, C_TEXT);
    } else {
        detail_cell(F_GNSS, NULL, 0);
    }

    motion_cells(a, buf, sizeof buf);

    position_cells(a, buf, sizeof buf);

    snprintf(
        buf, sizeof buf, "%.1f dBm \xC2\xB7 %lu %s", a->rssi_x2 / 2.0, (unsigned long)a->msgs, T(T_MSGS));
    localise(buf);
    detail_cell(F_SIGNAL, buf, C_TEXT);

    if (s_detail_map) {
        lv_obj_set_hidden(s_detail_map, !a->has_pos || s_detail_from_map);
        s_map_lat = a->lat;
        s_map_lon = a->lon;
    }
}

static void detail_tick(lv_timer_t *t)
{
    (void)t;
    detail_refresh();
}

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
    lv_obj_set_flex_align(
        s_detail_grid, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    static const int CAPS[F_COUNT] = {T_AIRLINE, T_ALT, T_GNSS_ALT, T_SPEED, T_TRACK, T_VRATE, T_SQUAWK,
        T_SEL_ALT, T_FROM_YOU, T_POSITION, T_SIGNAL};
    for (int i = 0; i < F_COUNT; i++) {
        s_detail_vals[i] = detail_field(s_detail_grid, CAPS[i], i >= F_DIST || i == F_AIRLINE);
    }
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
    if (s_detail_tick) {
        lv_timer_delete(s_detail_tick);
    }
    s_detail_tick = lv_timer_create(detail_tick, 1000, NULL);
}

static void detail_destroy(void)
{
    if (s_detail_tick) {
        lv_timer_delete(s_detail_tick);
        s_detail_tick = NULL;
    }
    s_detail_root = s_detail_title = s_detail_sub = s_detail_grid = NULL;
    s_detail_map = NULL;
    s_detail_airline_sub = NULL;
    memset(s_detail_vals, 0, sizeof s_detail_vals);
}

static void push_detail(uint32_t icao)
{
    s_detail_icao = icao;
    os_view_t v = {.on_create = detail_create,
        .on_destroy = detail_destroy,
        .on_back = s_map_origin ? detail_back : NULL};
    os_view_push(&v);
}
void traffic_adsb_detail_destroy(void)
{
    detail_destroy();
}

void traffic_adsb_open(uint32_t icao)
{
    s_map_origin = false;
    push_detail(icao);
}

/* ------------------------------------------------------------------ items */

static void item_paint(
    tr_item_t *it, const adsb_aircraft_t *a, bool ref, double rlat, double rlon, uint32_t now)
{
    char b2[32];
    it->src = TR_ADSB;
    it->id = a->icao;
    ident(a, it->title, sizeof it->title);
    it->title_dim = a->callsign[0] == '\0';
    it->mark = air_mark_adsb(a->category);

    /* The registry's model and registration fit on the summary line. Fall
     * back to operator or registry country when neither is available. */
    svc_adsb_info_t info;
    if (svc_adsb_lookup(a->icao, &info) && (info.type[0] || info.reg[0])) {
        snprintf(
            it->sub, sizeof it->sub, "%s%s%s", info.type, info.type[0] && info.reg[0] ? " · " : "", info.reg);
        it->sub_has_model = info.type[0] != '\0';
    } else {
        adsb_operator_t op;
        if (a->callsign[0] && svc_adsb_operator(a->callsign, &op)) {
            snprintf(it->sub, sizeof it->sub, "%s", op.radio[0] ? op.radio : op.name);
        } else {
            const char *cc = adsb_country(a->icao);
            if (cc) {
                snprintf(it->sub, sizeof it->sub, "%s", cc);
            }
        }
    }

    fmt_alt(it->alt, sizeof it->alt, a, true);
    if (a->has_alt && a->has_vrate && !a->on_ground && (a->vrate_fpm > 256 || a->vrate_fpm < -256)) {
        const size_t n = strlen(it->alt);
        snprintf(it->alt + n, sizeof it->alt - n, " %s", a->vrate_fpm > 0 ? LV_SYMBOL_UP : LV_SYMBOL_DOWN);
    }
    it->alt_colour = air_mark_adsb_colour(a);

    if (a->has_pos && ref) {
        const double d = adsb_distance_m(rlat, rlon, a->lat, a->lon);
        fmt_km(b2, sizeof b2, d);
        const char *dir = compass8(adsb_bearing_deg(rlat, rlon, a->lat, a->lon));
        if (a->has_speed) {
            snprintf(it->where, sizeof it->where, "%s %s \xC2\xB7 %.0f kt", b2, dir, a->speed_kt);
        } else {
            snprintf(it->where, sizeof it->where, "%s %s", b2, dir);
        }
    } else if (!a->has_pos) {
        snprintf(it->where, sizeof it->where, "%s", T(T_NO_POS));
    } else if (a->has_speed) {
        snprintf(it->where, sizeof it->where, "%.0f kt", a->speed_kt);
    } else {
        snprintf(it->where, sizeof it->where, T(T_AGO_FMT), (unsigned long)((now - a->last_ms) / 1000u));
    }
    it->where_warn = !a->has_pos;
    /* An emergency squawk is the one thing on this screen worth shouting. */
    it->alarm = (a->squawk[0] && emergency_squawk(a->squawk)) || a->emergency;

    it->has_pos = a->has_pos;
    it->lat = a->lat;
    it->lon = a->lon;
    it->has_track = a->has_track;
    it->track_deg = (float)a->track_deg;
    it->colour = it->alt_colour;
    ident(a, it->radar_name, sizeof it->radar_name);
    if (a->has_alt && !a->on_ground) {
        snprintf(it->radar_alt, sizeof it->radar_alt, "%03d", (int)((a->alt_ft + 50) / 100) % 1000);
    } else {
        it->radar_alt[0] = '\0';
    }
    it->age_ms = now - a->last_ms;
}

size_t traffic_adsb_items(tr_item_t *out, size_t cap, bool ref, double rlat, double rlon, uint32_t now)
{
    svc_adsb_poll(now);
    const adsb_table_t *t = svc_adsb_table();
    if (!t || !svc_adsb_running()) {
        return 0;
    }
    size_t n = 0;
    for (size_t i = 0; i < t->n && n < cap; i++) {
        memset(&out[n], 0, sizeof out[n]);
        item_paint(&out[n++], &t->e[i], ref, rlat, rlon, now);
    }
    return n;
}

void traffic_adsb_trails(
    lv_layer_t *layer, int32_t cx, int32_t cy, double scale, double rlat, double rlon, double range_m)
{
    const adsb_table_t *t = svc_adsb_table();
    if (!t || !svc_adsb_running()) {
        return;
    }
    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    line.width = 2;
    line.opa = LV_OPA_50;
    for (size_t i = 0; i < t->n; i++) {
        const adsb_aircraft_t *ac = &t->e[i];
        if (!ac->has_pos || adsb_distance_m(rlat, rlon, ac->lat, ac->lon) > range_m) {
            continue;
        }
        adsb_point_t pts[ADSB_TRACK_POINTS];
        const size_t np = adsb_track_read(ac, pts, ADSB_TRACK_POINTS);
        line.color = lv_color_hex(air_mark_adsb_colour(ac));
        for (size_t k = 1; k < np; k++) {
            double p[2][2];
            for (int q = 0; q < 2; q++) {
                const adsb_point_t *pt = &pts[k - 1 + (size_t)q];
                const double dd = adsb_distance_m(rlat, rlon, pt->lat, pt->lon);
                const double bb = adsb_bearing_deg(rlat, rlon, pt->lat, pt->lon) * M_PI / 180.0;
                p[q][0] = cx + sin(bb) * dd * scale;
                p[q][1] = cy - cos(bb) * dd * scale;
            }
            line.p1.x = (float)p[0][0];
            line.p1.y = (float)p[0][1];
            line.p2.x = (float)p[1][0];
            line.p2.y = (float)p[1][1];
            lv_draw_line(layer, &line);
        }
    }
}

/* The map's card asks for this: open the aircraft's detail. */
static void show_detail(uint32_t icao)
{
    os_app_open(TRAFFIC_APP_ID);
    if (strcmp(os_app_current(), TRAFFIC_APP_ID) != 0) {
        return;
    }
    s_map_origin = true;
    push_detail(icao);
}

void traffic_adsb_register(void)
{
    app_maps_set_adsb_handler(show_detail);
    /* The table keeps up while neither this app nor the map is open. */
    os_core_add_tick(svc_adsb_tick, "adsb");
}
