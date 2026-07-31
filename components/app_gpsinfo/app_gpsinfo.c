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
#include "os_i18n.h"
#include "os_list.h"
#include "svc_gnss.h"

#define SKY_SIZE 240
#define DOT      14
#define REFRESH  1000

enum { G_NAME, G_SKY, G_SIGNAL, G_STATUS, G_INVIEW, G_INUSE, G_NOFIX, G_FIX2D,
       G_FIX3D, G_LAT, G_LON, G_ALT, G_SPEED, G_COURSE, G_ACC, G_TIME,
       G_SEARCHING, G_COUNT };
static const char *const STR[OS_LANG_COUNT][G_COUNT] = {
    [OS_LANG_EN] = {[G_NAME] = "GPS Info", [G_SKY] = "Sky", [G_SIGNAL] = "Signal", [G_STATUS] = "Status", [G_INVIEW] = "In view", [G_INUSE] = "In use",
                    [G_NOFIX] = "No fix", [G_FIX2D] = "2D fix", [G_FIX3D] = "3D fix", [G_LAT] = "Latitude", [G_LON] = "Longitude",
                    [G_ALT] = "Altitude", [G_SPEED] = "Speed", [G_COURSE] = "Course", [G_ACC] = "Accuracy (HDOP)", [G_TIME] = "UTC",
                    [G_SEARCHING] = "Searching for satellites\xE2\x80\xA6"},
    [OS_LANG_ES] = {[G_NAME] = "Info GPS", [G_SKY] = "Cielo", [G_SIGNAL] = "Señal", [G_STATUS] = "Estado", [G_INVIEW] = "A la vista", [G_INUSE] = "En uso",
                    [G_NOFIX] = "Sin cobertura", [G_FIX2D] = "Cobertura 2D", [G_FIX3D] = "Cobertura 3D", [G_LAT] = "Latitud", [G_LON] = "Longitud",
                    [G_ALT] = "Altitud", [G_SPEED] = "Velocidad", [G_COURSE] = "Rumbo", [G_ACC] = "Precisión (HDOP)", [G_TIME] = "UTC",
                    [G_SEARCHING] = "Buscando satélites\xE2\x80\xA6"},
    [OS_LANG_FR] = {[G_NAME] = "Info GPS", [G_SKY] = "Ciel", [G_SIGNAL] = "Signal", [G_STATUS] = "État", [G_INVIEW] = "En vue", [G_INUSE] = "Utilisés",
                    [G_NOFIX] = "Pas de fix", [G_FIX2D] = "Fix 2D", [G_FIX3D] = "Fix 3D", [G_LAT] = "Latitude", [G_LON] = "Longitude",
                    [G_ALT] = "Altitude", [G_SPEED] = "Vitesse", [G_COURSE] = "Cap", [G_ACC] = "Précision (HDOP)", [G_TIME] = "UTC",
                    [G_SEARCHING] = "Recherche de satellites\xE2\x80\xA6"},
    [OS_LANG_DE] = {[G_NAME] = "GPS-Info", [G_SKY] = "Himmel", [G_SIGNAL] = "Signal", [G_STATUS] = "Status", [G_INVIEW] = "Sichtbar", [G_INUSE] = "Verwendet",
                    [G_NOFIX] = "Kein Fix", [G_FIX2D] = "2D-Fix", [G_FIX3D] = "3D-Fix", [G_LAT] = "Breite", [G_LON] = "Länge",
                    [G_ALT] = "Höhe", [G_SPEED] = "Geschwindigkeit", [G_COURSE] = "Kurs", [G_ACC] = "Genauigkeit (HDOP)", [G_TIME] = "UTC",
                    [G_SEARCHING] = "Suche nach Satelliten\xE2\x80\xA6"},
    [OS_LANG_IT] = {[G_NAME] = "Info GPS", [G_SKY] = "Cielo", [G_SIGNAL] = "Segnale", [G_STATUS] = "Stato", [G_INVIEW] = "In vista", [G_INUSE] = "In uso",
                    [G_NOFIX] = "Nessun fix", [G_FIX2D] = "Fix 2D", [G_FIX3D] = "Fix 3D", [G_LAT] = "Latitudine", [G_LON] = "Longitudine",
                    [G_ALT] = "Altitudine", [G_SPEED] = "Velocità", [G_COURSE] = "Rotta", [G_ACC] = "Precisione (HDOP)", [G_TIME] = "UTC",
                    [G_SEARCHING] = "Ricerca satelliti\xE2\x80\xA6"},
    [OS_LANG_PT] = {[G_NAME] = "Info GPS", [G_SKY] = "Céu", [G_SIGNAL] = "Sinal", [G_STATUS] = "Estado", [G_INVIEW] = "À vista", [G_INUSE] = "Em uso",
                    [G_NOFIX] = "Sem fix", [G_FIX2D] = "Fix 2D", [G_FIX3D] = "Fix 3D", [G_LAT] = "Latitude", [G_LON] = "Longitude",
                    [G_ALT] = "Altitude", [G_SPEED] = "Velocidade", [G_COURSE] = "Rumo", [G_ACC] = "Precisão (HDOP)", [G_TIME] = "UTC",
                    [G_SEARCHING] = "A procurar satélites\xE2\x80\xA6"},
};
static const char *T(int id)
{
    const char *s = STR[os_i18n_lang()][id];
    return s ? s : STR[OS_LANG_EN][id];
}
static const char *gpsinfo_name(void) { return T(G_NAME); }

/* Colour per constellation, so the sky reads at a glance. */
static uint32_t cons_color(gnss_cons_t c)
{
    switch (c) {
        case GNSS_CONS_GPS:     return 0x4c8dff;   /* NAVSTAR */
        case GNSS_CONS_GLONASS: return 0xe5484d;
        case GNSS_CONS_GALILEO: return 0x2f9e44;
        case GNSS_CONS_BEIDOU:  return 0xe3902b;
        default:                return 0x8b98a5;
    }
}
static const char *cons_name(gnss_cons_t c)
{
    switch (c) {
        case GNSS_CONS_GPS:     return "NAVSTAR";
        case GNSS_CONS_GLONASS: return "GLONASS";
        case GNSS_CONS_GALILEO: return "GALILEO";
        case GNSS_CONS_BEIDOU:  return "BEIDOU";
        default:                return "-";
    }
}

/* --- shared state --- */

static gnss_state_t s_state;
static gnss_sat_t   s_sats[GNSS_MAX_SATS];
static int          s_sat_count;
static lv_timer_t  *s_timer;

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
    lv_obj_set_style_border_color(r, lv_color_hex(0x30363d), LV_PART_MAIN);
    lv_obj_set_style_border_opa(r, opa, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(r, 0, LV_PART_MAIN);
    lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
}

static void sky_label(lv_obj_t *parent, const char *txt, lv_align_t align)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_color(l, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_align(l, align, 0, 0);
}

static void build_sky(lv_obj_t *tab)
{
    lv_obj_set_flex_flow(tab, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(tab, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_row(tab, 10, LV_PART_MAIN);
    lv_obj_set_flex_align(tab, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);

    /* counters, like the reference app */
    lv_obj_t *row = lv_obj_create(tab);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(row, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    for (int i = 0; i < 2; i++) {
        lv_obj_t *col = lv_obj_create(row);
        lv_obj_set_size(col, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(col, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(col, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(col, 0, LV_PART_MAIN);
        lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
        lv_obj_remove_flag(col, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *cap = lv_label_create(col);
        lv_label_set_text(cap, i == 0 ? T(G_INVIEW) : T(G_INUSE));
        lv_obj_set_style_text_color(cap, lv_color_hex(0x9aa4b2), LV_PART_MAIN);

        lv_obj_t *val = lv_label_create(col);
        lv_label_set_text(val, "0");
        lv_obj_set_style_text_color(val, lv_color_hex(0xffffff), LV_PART_MAIN);
        lv_obj_set_style_text_font(val, &aether_display_28, LV_PART_MAIN);
        if (i == 0) s_inview_val = val;
        else        s_inuse_val = val;
    }

    /* the dome */
    s_sky = lv_obj_create(tab);
    lv_obj_set_size(s_sky, SKY_SIZE, SKY_SIZE);
    lv_obj_set_style_radius(s_sky, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_sky, lv_color_hex(0x0d1b3a), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_sky, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_sky, lv_color_hex(0x30363d), LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_sky, 0, LV_PART_MAIN);
    lv_obj_remove_flag(s_sky, LV_OBJ_FLAG_SCROLLABLE);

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
        lv_obj_set_style_border_color(d, lv_color_hex(0xffffff), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(d, 0, LV_PART_MAIN);
        lv_obj_remove_flag(d, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(d, LV_OBJ_FLAG_HIDDEN);
        s_dots[i] = d;
    }
}

static void refresh_sky(void)
{
    if (!s_sky) return;

    int used = 0;
    for (int i = 0; i < s_sat_count; i++) if (s_sats[i].used) used++;
    lv_label_set_text_fmt(s_inview_val, "%d", s_sat_count);
    lv_label_set_text_fmt(s_inuse_val, "%d", used);

    const float centre = SKY_SIZE / 2.0f;
    const float span = centre - DOT;          /* horizon ring, minus the dot */

    for (int i = 0; i < GNSS_MAX_SATS; i++) {
        if (i >= s_sat_count) { lv_obj_add_flag(s_dots[i], LV_OBJ_FLAG_HIDDEN); continue; }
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
        lv_obj_remove_flag(s_dots[i], LV_OBJ_FLAG_HIDDEN);
    }
}

/* --- Signal tab --- */

static lv_obj_t *s_siglist;

static void build_signal_row(lv_obj_t *parent, int i, void *user)
{
    (void)user;
    if (i >= s_sat_count) return;
    const gnss_sat_t *s = &s_sats[i];

    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(row, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(row, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(row, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(row, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_column(row, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *prn = lv_label_create(row);
    lv_label_set_text_fmt(prn, "%u", (unsigned)s->prn);
    lv_obj_set_width(prn, 32);
    lv_obj_set_style_text_color(prn, lv_color_hex(0xe6edf3), LV_PART_MAIN);

    lv_obj_t *fix = lv_label_create(row);
    lv_label_set_text(fix, s->used ? LV_SYMBOL_GPS : LV_SYMBOL_CLOSE);
    lv_obj_set_style_text_color(fix,
        lv_color_hex(s->used ? 0x2f9e44 : 0x484f58), LV_PART_MAIN);

    /* Bar: full scale at 50 dB-Hz, coloured by usefulness. */
    lv_obj_t *track = lv_obj_create(row);
    lv_obj_set_height(track, 12);
    lv_obj_set_flex_grow(track, 1);
    lv_obj_set_style_bg_color(track, lv_color_hex(0x21262d), LV_PART_MAIN);
    lv_obj_set_style_border_width(track, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(track, 3, LV_PART_MAIN);
    lv_obj_set_style_pad_all(track, 0, LV_PART_MAIN);
    lv_obj_remove_flag(track, LV_OBJ_FLAG_SCROLLABLE);

    int pct = s->cno > 50 ? 100 : (s->cno * 2);
    uint32_t col = s->cno >= 35 ? 0x2f9e44 : (s->cno >= 25 ? 0xe3902b : 0xe5484d);
    lv_obj_t *fill = lv_obj_create(track);
    lv_obj_set_size(fill, LV_PCT(pct > 0 ? pct : 1), LV_PCT(100));
    lv_obj_align(fill, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_style_bg_color(fill, lv_color_hex(col), LV_PART_MAIN);
    lv_obj_set_style_border_width(fill, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(fill, 3, LV_PART_MAIN);
    lv_obj_remove_flag(fill, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *type = lv_label_create(row);
    lv_label_set_text(type, cons_name(s->cons));
    lv_obj_set_style_text_color(type, lv_color_hex(cons_color(s->cons)), LV_PART_MAIN);
}

static void build_signal(lv_obj_t *tab)
{
    lv_obj_set_flex_flow(tab, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(tab, 8, LV_PART_MAIN);
    s_siglist = os_list_create(tab);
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
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *k = lv_label_create(r);
    lv_label_set_text(k, key);
    lv_obj_set_style_text_color(k, lv_color_hex(0x9aa4b2), LV_PART_MAIN);

    lv_obj_t *v = lv_label_create(r);
    lv_label_set_text(v, "-");
    lv_obj_set_style_text_color(v, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    return v;
}

static void build_status(lv_obj_t *tab)
{
    lv_obj_set_flex_flow(tab, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(tab, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_row(tab, 10, LV_PART_MAIN);

    s_fix_lbl = lv_label_create(tab);
    lv_label_set_text(s_fix_lbl, T(G_SEARCHING));
    lv_obj_set_style_text_color(s_fix_lbl, lv_color_hex(0x9aa4b2), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_fix_lbl, &aether_font_16, LV_PART_MAIN);

    lv_obj_t *card = lv_obj_create(tab);
    lv_obj_set_width(card, LV_PCT(100));
    lv_obj_set_height(card, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_border_width(card, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(card, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(card, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(card, 2, LV_PART_MAIN);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    static const int KEYS[] = {G_LAT, G_LON, G_ALT, G_SPEED, G_COURSE, G_ACC, G_TIME};
    for (int i = 0; i < 7; i++) s_status_rows[i] = status_row(card, T(KEYS[i]));
}

static void refresh_status(void)
{
    if (!s_fix_lbl) return;

    const char *fix = s_state.fix == GNSS_FIX_3D ? T(G_FIX3D)
                    : s_state.fix == GNSS_FIX_2D ? T(G_FIX2D)
                                                 : T(G_NOFIX);
    lv_label_set_text(s_fix_lbl, s_state.valid ? fix : T(G_SEARCHING));
    lv_obj_set_style_text_color(s_fix_lbl,
        lv_color_hex(s_state.valid ? 0x2f9e44 : 0x9aa4b2), LV_PART_MAIN);

    char b[40];
    snprintf(b, sizeof(b), "%.6f°", s_state.lat);  lv_label_set_text(s_status_rows[0], b);
    snprintf(b, sizeof(b), "%.6f°", s_state.lon);  lv_label_set_text(s_status_rows[1], b);
    snprintf(b, sizeof(b), "%.0f m", (double)s_state.altitude_m);
    lv_label_set_text(s_status_rows[2], b);
    snprintf(b, sizeof(b), "%.1f km/h", (double)s_state.speed_kmh);
    lv_label_set_text(s_status_rows[3], b);
    snprintf(b, sizeof(b), "%.0f°", (double)s_state.course_deg);
    lv_label_set_text(s_status_rows[4], b);
    snprintf(b, sizeof(b), "%.2f", (double)s_state.hdop);
    lv_label_set_text(s_status_rows[5], b);
    snprintf(b, sizeof(b), "%02d:%02d:%02d", s_state.hour, s_state.minute, s_state.second);
    lv_label_set_text(s_status_rows[6], b);
}

/* --- app --- */

static void tick(lv_timer_t *t)
{
    (void)t;
    svc_gnss_state(&s_state);
    int n = svc_gnss_sats(s_sats, GNSS_MAX_SATS);
    bool count_changed = (n != s_sat_count);
    s_sat_count = n;

    refresh_sky();
    refresh_status();
    /* Rebuilding rows is only worth it when the satellite set changes size;
     * os_list re-renders the visible page. */
    if (s_siglist && count_changed) os_list_set(s_siglist, s_sat_count, build_signal_row, NULL);
}

static void on_create(lv_obj_t *root)
{
    svc_gnss_acquire();      /* released on close; the receiver then lingers */

    lv_obj_t *tv = lv_tabview_create(root);
    lv_tabview_set_tab_bar_size(tv, 42);
    lv_obj_set_size(tv, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(tv, LV_OPA_TRANSP, LV_PART_MAIN);

    build_sky(lv_tabview_add_tab(tv, T(G_SKY)));
    build_signal(lv_tabview_add_tab(tv, T(G_SIGNAL)));
    build_status(lv_tabview_add_tab(tv, T(G_STATUS)));

    s_timer = lv_timer_create(tick, REFRESH, NULL);
    tick(NULL);
}

static void on_destroy(void)
{
    if (s_timer) { lv_timer_delete(s_timer); s_timer = NULL; }
    /* Drop our hold. svc_gnss keeps the receiver warm for GNSS_LINGER_S so
     * bouncing in and out of the app doesn't pay for a fresh acquisition. */
    svc_gnss_release();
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

void app_gpsinfo_register(void) { os_app_register(&GPSINFO_APP); }
