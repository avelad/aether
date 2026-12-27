/*
 * GPS Info — sky plot, signal bars and fix status, over svc_gnss.
 *
 * The sky view is north-up: elevation maps to radius (90° at the centre, 0° at
 * the horizon) and azimuth to angle. Satellite dots are a fixed pool that gets
 * repositioned and shown/hidden, so a changing constellation never churns
 * LVGL objects.
 */
#include "aether_font.h"
#include "app_gpsinfo.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "aether_icons.h"
#include "os_core.h"
#include "os_metrics.h"
#include "os_palette.h"
#include "os_power.h"
#include "codes.h"
#include "os_codeview.h"
#include "os_i18n.h"
#include "os_fmt.h"
#include "os_signal.h"
#include "os_tabs.h"
#include "svc_gnss.h"
#include "esp_attr.h"

#define SKY_SIZE 240
#define DOT      14
#define REFRESH  1000

#include "app_gpsinfo_i18n_G.inc"

#define C_SKY 0x0d1b3a /* the night behind the satellites */

static const char *T(int id)
{
    const char *s = G_STR[os_i18n_lang()][id];
    return s ? s : G_STR[OS_LANG_EN][id];
}
static const char *gpsinfo_name(void)
{
    return T(G_NAME);
}

/* Colour per constellation, so the sky reads at a glance. */
static uint32_t cons_color(gnss_cons_t c)
{
    switch (c) {
    case GNSS_CONS_GPS:
        return 0x4c8dff;   /* NAVSTAR */
    case GNSS_CONS_GLONASS:
        return 0xe5484d;
    case GNSS_CONS_GALILEO:
        return 0x2f9e44;
    case GNSS_CONS_BEIDOU:
        return 0xe3902b;
    case GNSS_CONS_QZSS:
        return 0xd29922;
    default:
        return 0x8b98a5;
    }
}
static const char *cons_name(gnss_cons_t c)
{
    switch (c) {
    case GNSS_CONS_GPS:
        return "NAVSTAR";
    case GNSS_CONS_GLONASS:
        return "GLONASS";
    case GNSS_CONS_GALILEO:
        return "GALILEO";
    case GNSS_CONS_BEIDOU:
        return "BEIDOU";
    case GNSS_CONS_QZSS:
        return "QZSS";
    default:
        return "-";
    }
}

/* --- shared state --- */

static gnss_state_t s_state;
EXT_RAM_BSS_ATTR static gnss_sat_t s_sats[GNSS_MAX_SATS];
static int s_sat_count;
static lv_timer_t *s_timer;

/* --- Sky tab --- */

static lv_obj_t *s_sky;
static lv_obj_t *s_dots[GNSS_MAX_SATS];
static lv_obj_t *s_inview_val;
static lv_obj_t *s_inuse_val;

static void sky_ring(lv_obj_t *parent, int diameter, lv_opa_t opa)
{
    lv_obj_t *r = lv_obj_create(parent);
    lv_obj_set_size(r, diameter, diameter);
    lv_obj_center(r);
    lv_obj_set_style_radius(r, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(r, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(r, lv_color_hex(OS_C_LINE), LV_PART_MAIN);
    lv_obj_set_style_border_opa(r, opa, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(r, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(r, false);
    lv_obj_set_clickable(r, false);
}

static void sky_label(lv_obj_t *parent, const char *txt, lv_align_t align)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_color(l, lv_color_hex(OS_C_DIM), LV_PART_MAIN);
    lv_obj_align(l, align, 0, 0);
}

static void build_sky(lv_obj_t *tab)
{
    lv_obj_set_flex_flow(tab, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(tab, OS_MARGIN, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(tab, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_row(tab, 10, LV_PART_MAIN);
    lv_obj_set_flex_align(tab, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    /* counters, like the reference app */
    lv_obj_t *row = lv_obj_create(tab);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(row, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(row, false);

    for (int i = 0; i < 2; i++) {
        lv_obj_t *col = lv_obj_create(row);
        lv_obj_set_size(col, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(col, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(col, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(col, 0, LV_PART_MAIN);
        lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_scrollable(col, false);

        lv_obj_t *cap = lv_label_create(col);
        lv_label_set_text(cap, i == 0 ? T(G_INVIEW) : T(G_INUSE));
        lv_obj_set_style_text_color(cap, lv_color_hex(OS_C_DIM), LV_PART_MAIN);

        lv_obj_t *val = lv_label_create(col);
        lv_label_set_text(val, "0");
        lv_obj_set_style_text_color(val, lv_color_hex(OS_C_WHITE), LV_PART_MAIN);
        lv_obj_set_style_text_font(val, &aether_display_28, LV_PART_MAIN);
        if (i == 0) {
            s_inview_val = val;
        } else {
            s_inuse_val = val;
        }
    }

    /* the dome */
    s_sky = lv_obj_create(tab);
    lv_obj_set_size(s_sky, SKY_SIZE, SKY_SIZE);
    lv_obj_set_style_radius(s_sky, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_sky, lv_color_hex(C_SKY), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_sky, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_sky, lv_color_hex(OS_C_LINE), LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_sky, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(s_sky, false);

    sky_ring(s_sky, SKY_SIZE * 2 / 3, LV_OPA_60);   /* elevation 30° */
    sky_ring(s_sky, SKY_SIZE / 3, LV_OPA_60);       /* elevation 60° */
    sky_label(s_sky, "N", LV_ALIGN_TOP_MID);
    sky_label(s_sky, "E", LV_ALIGN_RIGHT_MID);
    sky_label(s_sky, "S", LV_ALIGN_BOTTOM_MID);
    sky_label(s_sky, "W", LV_ALIGN_LEFT_MID);

    for (int i = 0; i < GNSS_MAX_SATS; i++) {
        lv_obj_t *d = lv_obj_create(s_sky);
        lv_obj_set_size(d, DOT, DOT);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_border_width(d, 2, LV_PART_MAIN);
        lv_obj_set_style_border_color(d, lv_color_hex(OS_C_WHITE), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(d, 0, LV_PART_MAIN);
        lv_obj_set_scrollable(d, false);
        lv_obj_set_clickable(d, false);
        lv_obj_set_hidden(d, true);
        s_dots[i] = d;
    }
}

static void refresh_sky(void)
{
    if (!s_sky) {
        return;
    }

    int used = 0;
    for (int i = 0; i < s_sat_count; i++) {
        if (s_sats[i].used) {
            used++;
        }
    }
    lv_label_set_text_fmt(s_inview_val, "%d", s_sat_count);
    lv_label_set_text_fmt(s_inuse_val, "%d", used);

    const float centre = SKY_SIZE / 2.0f;
    const float span = centre - DOT;          /* horizon ring, minus the dot */

    for (int i = 0; i < GNSS_MAX_SATS; i++) {
        if (i >= s_sat_count) {
            lv_obj_set_hidden(s_dots[i], true);
            continue;
        }
        const gnss_sat_t *s = &s_sats[i];

        /* 90° elevation sits at the centre, 0° at the rim. */
        float r = span * (90.0f - (float)s->elevation) / 90.0f;
        float a = (float)s->azimuth * (float)M_PI / 180.0f;
        int x = (int)lroundf(centre + r * sinf(a) - DOT / 2.0f);
        int y = (int)lroundf(centre - r * cosf(a) - DOT / 2.0f);

        lv_obj_set_pos(s_dots[i], x, y);
        lv_obj_set_style_bg_color(s_dots[i], lv_color_hex(cons_color(s->cons)), LV_PART_MAIN);
        /* Filled = counted in the fix; hollow = merely tracked. */
        lv_obj_set_style_bg_opa(s_dots[i], s->used ? LV_OPA_COVER : LV_OPA_30, LV_PART_MAIN);
        lv_obj_set_style_border_opa(s_dots[i], s->used ? LV_OPA_COVER : LV_OPA_40, LV_PART_MAIN);
        lv_obj_set_hidden(s_dots[i], false);
    }
}

/* --- Signal tab --- */

static lv_obj_t *s_siglist;
static struct {
    lv_obj_t *row;
    lv_obj_t *prn;
    lv_obj_t *fix;
    lv_obj_t *bars;
    lv_obj_t *db;
    lv_obj_t *type;
} s_signal_rows[GNSS_MAX_SATS];

static void build_signal_row(lv_obj_t *parent, int i)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(row, lv_color_hex(OS_C_CARD), LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(row, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(row, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(row, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_column(row, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(row, false);

    lv_obj_t *prn = lv_label_create(row);
    lv_label_set_text(prn, "");
    /* 32 px was two digits' worth, and NMEA has three-digit satellites --
     * Galileo runs 301..336 and QZSS 193..199 -- so those rows overflowed and
     * shoved the rest of the line sideways.
     *
     * Content-sized with a floor rather than a bigger fixed number: the floor
     * keeps the column lined up for the ordinary one and two digit cases, and
     * content means no width can ever be too small again. The bar beside it has
     * flex_grow, so whatever this takes comes out of the bar rather than out of
     * the layout. */
    lv_obj_set_width(prn, LV_SIZE_CONTENT);
    lv_obj_set_style_min_width(prn, 52, LV_PART_MAIN);
    lv_obj_set_style_text_color(prn, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);

    lv_obj_t *fix = lv_label_create(row);
    lv_label_set_text(fix, LV_SYMBOL_CLOSE);

    lv_obj_t *type = lv_label_create(row);
    lv_label_set_text(type, "");
    lv_obj_set_flex_grow(type, 1);

    lv_obj_t *bars = os_signal_bars(row);

    /* THE NUMBER, NOT JUST THE COLOUR.
     *
     * The bars say "strong" or "weak"; C/N0 says which side of usable. Above
     * about 35 dB-Hz a satellite can carry its navigation message, below 30 it
     * cannot -- and a receiver that cannot demodulate ephemeris never fixes no
     * matter how many satellites it lists. That distinction is the whole
     * difference between "no sky" and "the signal is arriving too weak", and a
     * row of bars cannot make it. */
    lv_obj_t *db = lv_label_create(row);
    lv_label_set_text(db, "");
    lv_obj_set_style_text_color(db, lv_color_hex(OS_C_DIM), LV_PART_MAIN);
    lv_obj_set_style_text_align(db, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_set_width(db, 128);

    s_signal_rows[i].row = row;
    s_signal_rows[i].prn = prn;
    s_signal_rows[i].fix = fix;
    s_signal_rows[i].bars = bars;
    s_signal_rows[i].db = db;
    s_signal_rows[i].type = type;
}

static void refresh_signal(void)
{
    if (!s_siglist) {
        return;
    }

    /* Keep the row objects alive: cleaning the list resets its scroll and
     * interrupts a drag whenever satellites enter or leave the snapshot. */
    for (int i = 0; i < GNSS_MAX_SATS; i++) {
        if (i >= s_sat_count) {
            if (s_signal_rows[i].row) {
                lv_obj_set_hidden(s_signal_rows[i].row, true);
            }
            continue;
        }
        if (!s_signal_rows[i].row) {
            build_signal_row(s_siglist, i);
        }
        const gnss_sat_t *s = &s_sats[i];
        lv_obj_set_hidden(s_signal_rows[i].row, false);
        lv_label_set_text_fmt(s_signal_rows[i].prn, "%u", (unsigned)s->prn);
        lv_label_set_text(s_signal_rows[i].fix, s->used ? LV_SYMBOL_GPS : LV_SYMBOL_CLOSE);
        lv_obj_set_style_text_color(
            s_signal_rows[i].fix, lv_color_hex(s->used ? OS_C_GOOD : OS_C_FAINT), LV_PART_MAIN);
        /* No C/N0: the almanac says it is up there, but nothing is heard. */
        char db[24] = "\xE2\x80\x94";
        if (s->cno) {
            os_fmt_unit(db, sizeof db, s->cno, 0, "dB-Hz");
        }
        os_signal_bars_set(s_signal_rows[i].bars, s->cno ? os_signal_level(OS_SIGNAL_GNSS, s->cno) : 0);
        lv_label_set_text(s_signal_rows[i].db, db);
        lv_label_set_text(s_signal_rows[i].type, cons_name(s->cons));
        lv_obj_set_style_text_color(s_signal_rows[i].type, lv_color_hex(cons_color(s->cons)), LV_PART_MAIN);
    }
}

static void build_signal(lv_obj_t *tab)
{
    lv_obj_set_flex_flow(tab, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(tab, OS_MARGIN, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(tab, 16, LV_PART_MAIN);
    s_siglist = lv_obj_create(tab);
    lv_obj_set_width(s_siglist, LV_PCT(100));
    lv_obj_set_flex_grow(s_siglist, 1);
    lv_obj_set_style_bg_opa(s_siglist, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_siglist, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_siglist, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_siglist, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_siglist, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(s_siglist, LV_DIR_VER);
}

/* --- Status tab --- */

static lv_obj_t *s_status_rows[8];
static lv_obj_t *s_fix_lbl;

static lv_obj_t *status_row(lv_obj_t *card, const char *key)
{
    lv_obj_t *r = lv_obj_create(card);
    lv_obj_set_width(r, LV_PCT(100));
    lv_obj_set_height(r, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(r, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(r, 9, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(r, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(r, false);

    lv_obj_t *k = lv_label_create(r);
    lv_label_set_text(k, key);
    lv_obj_set_style_text_color(k, lv_color_hex(OS_C_DIM), LV_PART_MAIN);

    lv_obj_t *v = lv_label_create(r);
    lv_label_set_text(v, "-");
    lv_obj_set_style_text_color(v, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
    return v;
}

static lv_obj_t *s_share;

/* Nothing to share without a fix, and a code holding 0,0 would be worse than no
 * code at all -- it is a real place in the Gulf of Guinea and somebody would
 * eventually drive there. */
static void share_cb(lv_event_t *e)
{
    (void)e;
    if (!s_state.valid) {
        return;
    }
    char payload[64];
    char caption[64];
    codes_payload_geo(payload, sizeof payload, s_state.lat, s_state.lon);
    os_fmt_coords(caption, sizeof caption, s_state.lat, s_state.lon, 5);
    os_codeview_show(payload, T(G_SHARE), caption);
}

static void build_status(lv_obj_t *tab)
{
    lv_obj_set_flex_flow(tab, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(tab, OS_MARGIN, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(tab, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_row(tab, 10, LV_PART_MAIN);

    s_fix_lbl = lv_label_create(tab);
    lv_label_set_text(s_fix_lbl, T(G_NOFIX));
    lv_obj_set_style_text_color(s_fix_lbl, lv_color_hex(OS_C_DIM), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_fix_lbl, &aether_font_16, LV_PART_MAIN);

    lv_obj_t *card = lv_obj_create(tab);
    lv_obj_set_width(card, LV_PCT(100));
    lv_obj_set_height(card, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(card, lv_color_hex(OS_C_CARD), LV_PART_MAIN);
    lv_obj_set_style_border_width(card, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(card, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(card, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(card, 2, LV_PART_MAIN);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(card, false);

    static const int KEYS[] = {G_LAT, G_LON, G_ALT, G_SPEED, G_COURSE, G_ACC, G_TIME};
    for (int i = 0; i < 7; i++) {
        s_status_rows[i] = status_row(card, T(KEYS[i]));
    }

    /* Hand the position to a phone. This device knows where it is and the phone
     * beside it may not; a geo: code is the shortest path between the two, and
     * it needs no network on either side. */
    s_share = lv_button_create(tab);
    lv_obj_set_width(s_share, LV_PCT(100));
    lv_obj_set_style_min_height(s_share, OS_ROW_MIN, LV_PART_MAIN);  /* §2's floor */
    lv_obj_set_style_bg_color(s_share, lv_color_hex(OS_C_BTN), LV_PART_MAIN);
    lv_obj_set_style_radius(s_share, 10, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(s_share, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(s_share, share_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *sl = lv_label_create(s_share);
    lv_label_set_text(sl, T(G_SHARE));
    lv_obj_center(sl);
}

static void refresh_status(void)
{
    if (!s_fix_lbl) {
        return;
    }

    const char *fix;
    if (s_state.fix == GNSS_FIX_3D) {
        fix = T(G_FIX3D);
    } else if (s_state.fix == GNSS_FIX_2D) {
        fix = T(G_FIX2D);
    } else {
        fix = T(G_NOFIX);
    }
    lv_label_set_text(s_fix_lbl, s_state.valid ? fix : T(G_NOFIX));
    lv_obj_set_style_text_color(s_fix_lbl, lv_color_hex(s_state.valid ? OS_C_GOOD : OS_C_DIM), LV_PART_MAIN);

    char b[40];
    char n[24];
    os_fmt_num(n, sizeof n, s_state.lat, 6, 6);
    snprintf(b, sizeof(b), "%s°", n);
    lv_label_set_text(s_status_rows[0], b);
    os_fmt_num(n, sizeof n, s_state.lon, 6, 6);
    snprintf(b, sizeof(b), "%s°", n);
    lv_label_set_text(s_status_rows[1], b);
    os_fmt_unit(b, sizeof(b), s_state.altitude_m, 0, "m");
    lv_label_set_text(s_status_rows[2], b);
    os_fmt_unit(b, sizeof(b), s_state.speed_kmh, 1, "km/h");
    lv_label_set_text(s_status_rows[3], b);
    snprintf(b, sizeof(b), "%.0f°", (double)s_state.course_deg);
    lv_label_set_text(s_status_rows[4], b);
    os_fmt_num(b, sizeof(b), s_state.hdop, 2, 2);
    lv_label_set_text(s_status_rows[5], b);
    /* Date as well as time. A UTC clock with no date cannot be checked against
     * anything -- and this row is now the one place to see what the receiver
     * actually decoded, which is exactly what was needed to work out why the
     * system clock was not following it. ISO order, because this is a readout
     * and not a locale-formatted date. */
    if (s_state.year >= 2000) {
        snprintf(b, sizeof(b), "%04d-%02d-%02d %02d:%02d:%02d", s_state.year, s_state.month, s_state.day,
            s_state.hour, s_state.minute, s_state.second);
    } else {
        snprintf(b, sizeof(b), "%02d:%02d:%02d", s_state.hour, s_state.minute, s_state.second);
    }
    lv_label_set_text(s_status_rows[6], b);

    /* Off until there is something true to share. The dimming and the dead
     * press say so; the affordance is enough on its own, with no relabel. */
    if (s_share) {
        lv_obj_set_style_opa(s_share, s_state.valid ? LV_OPA_COVER : LV_OPA_40, LV_PART_MAIN);
        if (s_state.valid) {
            lv_obj_set_clickable(s_share, true);
        } else {
            lv_obj_set_clickable(s_share, false);
        }
    }
}

/* --- app --- */

enum {
    TAB_COUNT = 3
};
static lv_obj_t *s_tabs;
static lv_obj_t *s_pages[TAB_COUNT];

static void tick(lv_timer_t *t)
{
    (void)t;
    svc_gnss_state(&s_state);
    s_sat_count = svc_gnss_sats(s_sats, GNSS_MAX_SATS);

    refresh_sky();
    refresh_status();
    refresh_signal();
}

static void tab_cb(lv_event_t *e)
{
    const int on = (int)(intptr_t)lv_event_get_user_data(e);
    os_tabs_set(s_tabs, on);
    for (int i = 0; i < TAB_COUNT; i++) {
        lv_obj_set_hidden(s_pages[i], i != on);
    }
}

static void on_create(lv_obj_t *root)
{
    /* THE SCREEN STAYS ON WHILE THIS APP IS OPEN. It is here to be watched --
     * a reading that changes as you move, or a scan filling in front of you --
     * and a screen that goes dark mid-look is the app failing at its one job.
     * Released on the way out, which restarts the user's own timeout from that
     * moment. */
    os_power_wake_lock();
    svc_gnss_acquire();      /* released on close; the receiver then lingers */

    /* Tabs reach the navigation rail; each tab pads its own content. */
    lv_obj_set_style_pad_all(root, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(root, 0, LV_PART_MAIN);
    s_tabs = os_tabs(root, OS_C_LINK);
    static const int NAMES[TAB_COUNT] = {G_SKY, G_SIGNAL, G_STATUS};
    for (int i = 0; i < TAB_COUNT; i++) {
        os_tab(s_tabs, T(NAMES[i]), i == 0, tab_cb, (void *)(intptr_t)i);
        s_pages[i] = lv_obj_create(root);
        lv_obj_set_width(s_pages[i], LV_PCT(100));
        lv_obj_set_flex_grow(s_pages[i], 1);
        lv_obj_set_style_bg_opa(s_pages[i], LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(s_pages[i], 0, LV_PART_MAIN);
        lv_obj_set_hidden(s_pages[i], i != 0);
    }
    build_sky(s_pages[0]);
    build_signal(s_pages[1]);
    build_status(s_pages[2]);

    s_timer = lv_timer_create(tick, REFRESH, NULL);
    tick(NULL);
}

static void on_destroy(void)
{
    os_power_wake_unlock();
    if (s_timer) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
    /* Drop our hold. svc_gnss keeps the receiver warm for GNSS_LINGER_S so
     * bouncing in and out of the app doesn't pay for a fresh acquisition. */
    svc_gnss_release();
    s_sat_count = 0;
    memset(s_signal_rows, 0, sizeof(s_signal_rows));
    s_sky = s_siglist = s_fix_lbl = NULL;
    s_inview_val = s_inuse_val = NULL;
    memset(s_dots, 0, sizeof(s_dots));
    memset(s_status_rows, 0, sizeof(s_status_rows));
}

static const os_app_t GPSINFO_APP = {
    .id = "gpsinfo",
    .name = gpsinfo_name,
    .icon = AETHER_SYM_GPSINFO,
    .color = 0x1f6feb,
    .needs_gps = true,
    .on_create = on_create,
    .on_destroy = on_destroy,
};

void app_gpsinfo_register(void)
{
    os_app_register(&GPSINFO_APP);
}
