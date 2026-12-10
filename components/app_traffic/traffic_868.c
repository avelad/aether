/*
 * The 868 MHz side of Air traffic: FLARM, ADS-L and FANET, heard by the
 * LR2021 when svc_air's choice is one of them.
 *
 * Only what the packet says. FLARM encrypts the position, so a FLARM aircraft
 * is an address and a signal, and the detail says why rather than leaving an
 * empty Position for somebody to puzzle over. Track and speed are derived from
 * two positions (svc_air.h); nothing here decodes a field the decoder was not
 * tested against.
 */
#include "traffic_internal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "lvgl.h"

#include "aether_font.h"
#include "adsb.h"
#include "app_maps.h"
#include "os_core.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_metrics.h"
#include "svc_air.h"

#include "app_traffic_i18n_F.inc"

static const char *T(int id)
{
    const char *s = F_STR[os_i18n_lang()][id];
    return s ? s : F_STR[OS_LANG_EN][id];
}

#define C_TEXT  0xe6edf3
#define C_DIM   0x98a5b4
#define C_CARD  0x161b22
#define C_AMBER 0xf0b849
static const char *const PROTO_NAME[SVC_AIR_PROTO_COUNT] = {"FLARM", "ADS-L", "FANET"};
/* Match the protocol markers on the map. */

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

/* A FANET address is the vendor and the device, written the way FANET's own
 * tools write it; the others are 24 bits. */
static void ident(const svc_air_aircraft_t *a, char *out, size_t cap)
{
    if (a->proto == SVC_AIR_FANET) {
        snprintf(out, cap, "%02lX:%04lX", (unsigned long)(a->addr >> 16), (unsigned long)(a->addr & 0xFFFF));
    } else {
        snprintf(out, cap, "%06lX", (unsigned long)a->addr);
    }
}

static uint8_t src_of(uint8_t proto)
{
    if (proto == SVC_AIR_FLARM) {
        return TR_FLARM;
    }
    if (proto == SVC_AIR_ADSL) {
        return TR_ADSL;
    }
    return TR_FANET;
}

/* ------------------------------------------------------------------ items */

size_t traffic_868_items(tr_item_t *out, size_t cap, bool ref, double rlat, double rlon, uint32_t now)
{
    (void)now;
    svc_air_poll();
    const svc_air_table_t *t = svc_air_table();
    if (!t) {
        return 0;
    }
    size_t n = 0;
    for (size_t i = 0; i < t->n && n < cap; i++) {
        const svc_air_aircraft_t *a = &t->e[i];
        tr_item_t *it = &out[n++];
        memset(it, 0, sizeof *it);
        it->src = src_of(a->proto);
        it->id = a->addr;
        ident(a, it->title, sizeof it->title);
        it->title_dim = true;
        it->mark = air_mark_868(a);
        /* The tag already names the protocol; the subtitle says how it moves. */
        if (a->proto == SVC_AIR_FLARM && !a->has_pos) {
            snprintf(it->sub, sizeof it->sub, "%s", T(T_POS_ENC));
        } else if (a->has_track) {
            snprintf(
                it->sub, sizeof it->sub, "%.0f km/h \xC2\xB7 %.0f\xC2\xB0", a->speed_ms * 3.6, a->track_deg);
        }
        if (a->has_alt) {
            snprintf(it->alt, sizeof it->alt, "%ld m", (long)a->alt_m);
            it->alt_colour = C_TEXT;
        }
        char km[24];
        if (a->has_pos && ref) {
            const double d = adsb_distance_m(rlat, rlon, a->lat, a->lon);
            fmt_km(km, sizeof km, d);
            snprintf(it->where, sizeof it->where, "%s %s \xC2\xB7 %.0f dBm", km,
                compass8(adsb_bearing_deg(rlat, rlon, a->lat, a->lon)), a->rssi_x2 / 2.0);
        } else if (!a->has_pos) {
            snprintf(it->where, sizeof it->where, "%.0f dBm", a->rssi_x2 / 2.0);
            /* FLARM never says where it is: that is not a fault to flag. */
            it->where_warn = a->proto != SVC_AIR_FLARM;
        } else {
            snprintf(it->where, sizeof it->where, "%.0f dBm", a->rssi_x2 / 2.0);
        }
        it->has_pos = a->has_pos;
        it->lat = a->lat;
        it->lon = a->lon;
        it->has_track = a->has_track;
        it->track_deg = a->track_deg;
        it->colour = air_mark_868_colour(a->proto);
        snprintf(it->radar_name, sizeof it->radar_name, "%s", it->title);
        if (a->has_alt) {
            /* radar_alt[] fits five digits and " m"; no aircraft is higher. */
            long alt = a->alt_m;
            if (alt > 99999) {
                alt = 99999;
            } else if (alt < -9999) {
                alt = -9999;
            }
            snprintf(it->radar_alt, sizeof it->radar_alt, "%ld m", alt);
        }
    }
    return n;
}

/* ----------------------------------------------------------------- detail */

static uint8_t s_proto;
/* Opened from the map's card: Back returns to the same map view. */
static bool s_map_origin, s_from_map;
static uint32_t s_addr;
static lv_obj_t *s_root, *s_title, *s_sub, *s_grid, *s_map, *s_enc;
enum {
    V_ALT,
    V_SPEED,
    V_TRACK,
    V_DIST,
    V_POS,
    V_SIGNAL,
    V_LAST,
    V_COUNT
};
static lv_obj_t *s_vals[V_COUNT];
static lv_timer_t *s_tick;
static double s_map_lat, s_map_lon;

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), LV_PART_MAIN);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_label_set_text(l, "");
    return l;
}

static void set_text(lv_obj_t *l, const char *s)
{
    if (strcmp(lv_label_get_text(l), s) != 0) {
        lv_label_set_text(l, s);
    }
}

static lv_obj_t *field(lv_obj_t *grid, int caption, bool wide)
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
    lv_label_set_text(label(cell, &aether_font_20, C_DIM), T(caption));
    return label(cell, &aether_font_26, C_TEXT);
}

static void cell(int f, const char *v)
{
    lv_obj_set_hidden(lv_obj_get_parent(s_vals[f]), v == NULL);
    if (v) {
        set_text(s_vals[f], v);
    }
}

static void refresh(void)
{
    if (!s_root) {
        return;
    }
    svc_air_poll();
    const svc_air_aircraft_t *a = svc_air_find(s_proto, s_addr);
    if (!a) {
        set_text(s_sub, T(T_GONE));
        lv_obj_set_hidden(s_grid, true);
        lv_obj_set_hidden(s_map, true);
        lv_obj_set_hidden(s_enc, true);
        return;
    }
    char buf[96];
    char km[32];
    ident(a, buf, sizeof buf);
    set_text(s_title, buf);
    if (a->proto == SVC_AIR_FANET) {
        snprintf(buf, sizeof buf, "%s \xC2\xB7 %s 0x%02X", PROTO_NAME[a->proto], T(T_VENDOR), a->addr_type);
    } else {
        snprintf(buf, sizeof buf, "%s", PROTO_NAME[a->proto]);
    }
    set_text(s_sub, buf);
    lv_obj_set_hidden(s_grid, false);
    lv_obj_set_hidden(s_enc, a->proto != SVC_AIR_FLARM);

    if (a->has_alt) {
        snprintf(buf, sizeof buf, "%ld m", (long)a->alt_m);
        cell(V_ALT, buf);
    } else {
        cell(V_ALT, NULL);
    }
    if (a->has_track) {
        snprintf(buf, sizeof buf, "%.0f km/h", a->speed_ms * 3.6);
        cell(V_SPEED, buf);
        snprintf(buf, sizeof buf, "%03.0f\xC2\xB0 %s", a->track_deg, compass8(a->track_deg));
        cell(V_TRACK, buf);
    } else {
        cell(V_SPEED, NULL);
        cell(V_TRACK, NULL);
    }
    double rlat;
    double rlon;
    if (a->has_pos && traffic_reference(&rlat, &rlon)) {
        const double b = adsb_bearing_deg(rlat, rlon, a->lat, a->lon);
        fmt_km(km, sizeof km, adsb_distance_m(rlat, rlon, a->lat, a->lon));
        snprintf(buf, sizeof buf, "%s \xC2\xB7 %03.0f\xC2\xB0 %s", km, b, compass8(b));
        cell(V_DIST, buf);
    } else {
        cell(V_DIST, NULL);
    }
    if (a->has_pos) {
        snprintf(buf, sizeof buf, dec_sep() == '.' ? "%.5f, %.5f" : "%.5f; %.5f", a->lat, a->lon);
        localise(buf);
        cell(V_POS, buf);
    } else {
        cell(V_POS, NULL);
    }
    if (a->proto == SVC_AIR_FANET) {
        snprintf(buf, sizeof buf, "%.1f dBm \xC2\xB7 SNR %.1f dB \xC2\xB7 %lu %s", a->rssi_x2 / 2.0,
            a->snr_x4 / 4.0, (unsigned long)a->frames, T(T_MSGS));
    } else {
        snprintf(buf, sizeof buf, "%.1f dBm \xC2\xB7 %lu %s", a->rssi_x2 / 2.0, (unsigned long)a->frames,
            T(T_MSGS));
    }
    localise(buf);
    cell(V_SIGNAL, buf);
    snprintf(buf, sizeof buf, T(T_AGO_FMT), (unsigned long)((svc_air_now_ms() - a->last_ms) / 1000u));
    cell(V_LAST, buf);

    lv_obj_set_hidden(s_map, !a->has_pos || s_from_map);
    s_map_lat = a->lat;
    s_map_lon = a->lon;
}

static void tick_cb(lv_timer_t *t)
{
    (void)t;
    refresh();
}

static void map_open(lv_event_t *e)
{
    (void)e;
    os_haptic_tick();
    app_maps_focus_air(s_proto, s_addr, s_map_lat, s_map_lon);
    os_app_open("maps");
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

static void detail_create(lv_obj_t *root)
{
    s_root = root;
    lv_obj_set_scrollable(root, true);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 16, LV_PART_MAIN);

    s_from_map = s_map_origin && app_maps_has_return();
    if (s_from_map) {
        lv_obj_t *back = lv_button_create(root);
        lv_obj_set_size(back, LV_PCT(100), OS_ROW_MIN);
        lv_obj_add_event_cb(back, return_map_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *bl = lv_label_create(back);
        lv_label_set_text(bl, T(T_RETURN_MAP));
        lv_obj_center(bl);
    }

    s_title = label(root, &aether_font_32, 0xffffff);
    s_sub = label(root, &aether_font_20, C_DIM);

    /* Said once, in the place the position would be. */
    s_enc = lv_obj_create(root);
    lv_obj_set_size(s_enc, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(s_enc, lv_color_hex(0x2a2210), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_enc, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_enc, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_enc, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_enc, 6, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_enc, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(s_enc, false);
    lv_obj_set_clickable(s_enc, false);
    lv_label_set_text(label(s_enc, &aether_font_26, C_AMBER), T(T_POS_ENC));
    lv_label_set_text(label(s_enc, &aether_font_20, C_DIM), T(T_POS_ENC_HINT));

    s_grid = lv_obj_create(root);
    lv_obj_set_size(s_grid, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(s_grid, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_grid, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_grid, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_grid, 16, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(s_grid, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_scrollable(s_grid, false);
    lv_obj_set_clickable(s_grid, false);
    static const int CAPS[V_COUNT] = {T_ALT, T_SPEED, T_TRACK, T_FROM_YOU, T_POSITION, T_SIGNAL, T_LAST};
    for (int i = 0; i < V_COUNT; i++) {
        s_vals[i] = field(s_grid, CAPS[i], i == V_ALT ? false : i >= V_DIST);
    }

    s_map = lv_button_create(root);
    lv_obj_set_size(s_map, LV_PCT(100), OS_ROW_MIN);
    lv_obj_add_event_cb(s_map, map_open, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(s_map);
    lv_label_set_text(l, T(T_VIEW_MAP));
    lv_obj_center(l);

    refresh();
    if (s_tick) {
        lv_timer_delete(s_tick);
    }
    s_tick = lv_timer_create(tick_cb, 1000, NULL);
}

void traffic_868_detail_destroy(void)
{
    if (s_tick) {
        lv_timer_delete(s_tick);
        s_tick = NULL;
    }
    s_root = s_title = s_sub = s_grid = s_map = s_enc = NULL;
    memset(s_vals, 0, sizeof s_vals);
}

static void push_detail(uint8_t proto, uint32_t addr)
{
    s_proto = proto;
    s_addr = addr;
    os_view_t v = {.on_create = detail_create,
        .on_destroy = traffic_868_detail_destroy,
        .on_back = s_map_origin ? detail_back : NULL};
    os_view_push(&v);
}

void traffic_868_open(uint8_t proto, uint32_t addr)
{
    s_map_origin = false;
    push_detail(proto, addr);
}

/* The map's card asks for this: open the aircraft's detail in the app. */
static void show_detail(uint8_t proto, uint32_t addr)
{
    os_app_open(TRAFFIC_APP_ID);
    if (strcmp(os_app_current(), TRAFFIC_APP_ID) != 0) {
        return;
    }
    s_map_origin = true;
    push_detail(proto, addr);
}

void traffic_868_register(void)
{
    app_maps_set_air_handler(show_detail);
}
