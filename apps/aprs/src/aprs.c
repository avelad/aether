/*
 * APRS — the amateur radio stations and voice repeaters that LoRa-APRS
 * announces around you (docs/apps/APRS.md). An external app: built from
 * apps/aprs/ and loaded from the microSD (docs/apps/EXTERNAL-APPS.md).
 *
 * The radio is os_rf.h's LORA mode, on the channel each country uses.
 * aprs_packet.c reads the packets and aprs_store.c keeps what they say, on the
 * card, until thirty days go by without hearing it. The points go to Maps as
 * a layer. Nothing is sent, neither by radio nor to the internet.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "aether/app.h"
#include "aether_font.h"
#include "aether_icons.h"
#include "esp_timer.h"
#include "lvgl.h"
#include "os_appdata.h"
#include "os_i18n.h"
#include "os_location.h"
#include "os_map.h"
#include "os_metrics.h"
#include "os_modal.h"
#include "os_rf.h"
#include "os_svc.h"
#include "os_time.h"
#include "aprs_packet.h"
#include "aprs_store.h"

#include "aprs_i18n_T.inc"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}

#define C_CARD   0x161b22
#define C_BTN    0x26303b
#define C_TEXT   0xe6edf3
#define C_DIM    0x9da7b3
#define C_ACCENT 0xff8a65
#define C_DARK   0x2a1008
#define C_DIRECT 0x3fd97f /* the author's own signal */
#define C_RELAY  0xc9d1d9
#define C_YOU    0x4c8dff
#define C_WARN   0xffb020
#define C_DANGER 0xff7b72
#define C_DANGER_BG 0x3d1c22

#define NBSP "\xC2\xA0"

#define OWNER       "aprs"
#define FRAMES_MAX  40
#define ROWS_MAX    150 /* more than this in a list says how many are left */
#define TICK_MS     200
#define REORDER_US  (5 * 1000000LL)   /* the list moves no more often than this */
#define SAVE_US     (120 * 1000000LL) /* and the card is not written more often */
#define RESAVE_US   (5 * 1000000LL)   /* after it failed */

#define BW_HZ     125000u
#define SYNC_WORD 0x12

/* ------------------------------------------------------------------ state */

typedef struct {
    int name;
    uint32_t freq_hz;
    uint8_t sf;
} channel_t;

/* Where LoRa-APRS is, by country. */
static const channel_t CHANNELS[] = {
    {T_CH_EUROPE, 433775000, 12},
    {T_CH_POLAND, 434855000, 9},
    {T_CH_UK, 439912500, 12},
};
#define CHANNEL_COUNT ((int)(sizeof CHANNELS / sizeof CHANNELS[0]))

typedef struct {
    int64_t t_us;
    int16_t rssi_x2;
    int8_t snr_x4;
    uint8_t len;
    uint8_t raw[255];
} heard_t;

enum { TAB_STATIONS, TAB_REPEATERS, TAB_FRAMES };
enum { LIST_STATIONS, LIST_REPEATERS, LISTS };
typedef enum { SORT_RECENT, SORT_NEAR, SORT_SIGNAL, SORT_COUNTS, SORT_NAME, SORT_FREQ, SORT_COUNT } sort_t;
typedef enum { SHOW_ALL, SHOW_MOVING, SHOW_FIXED, SHOW_DIGI, SHOW_WEATHER, SHOW_REPEATER, SHOW_OBJECT, SHOW_COUNT } show_t;
typedef enum { BAND_ALL, BAND_2M, BAND_70CM, BAND_OTHER, BAND_COUNT } band_t;
typedef enum { MODE_ALL, MODE_FM, MODE_DIGITAL, MODE_COUNT } mode_t_;

/* A row of the list. Rows stay where they are and are filled with whichever
 * entry comes there, so the list grows and is put in order without moving
 * under the finger. */
typedef struct {
    lv_obj_t *row, *icon, *title, *sub, *right, *state;
    int entry;
} row_t;

static aprs_store_t *s_store;
static heard_t *s_heard; /* FRAMES_MAX, a ring, newest at s_heard_head - 1 */
static int s_heard_head, s_heard_count;
static bool s_unsaved;     /* the store has what the card does not */
static bool s_no_card;     /* the last write failed */
static bool s_map_old;     /* and the layer on Maps */
static int64_t s_save_us;  /* when the next write is due; 0 = at once */

static os_rf_session_t *s_sess;
static os_rf_info_t s_info;
static int s_radio;        /* its index, or -1 */
static int s_radio_count;
static int64_t s_reopen_us;
static int s_channel;

static os_location_t s_here;

/* How the lists are looked at. The order is a preference and is kept; a
 * filter is about what is around now and starts off each time. */
static uint8_t s_sort[LISTS];
static show_t s_show;
static bool s_direct;
static band_t s_band;
static mode_t_ s_mode;
static uint16_t s_order[APRS_ENTRIES_MAX];
static double s_km[APRS_ENTRIES_MAX]; /* by entry; negative = not known */
static int64_t s_age[APRS_ENTRIES_MAX];
static int s_shown;
static int64_t s_ordered_us;

static lv_obj_t *s_root;
static lv_timer_t *s_tick;
static bool s_pending;
static bool s_wide;
static int s_tab;
static int s_detail = -1;  /* the entry open, or -1 for the tabs */
static bool s_from_map;    /* the detail was opened from its point on Maps */
static bool s_dirty;       /* the screen's structure changed */
static int64_t s_last_render_us;

static lv_obj_t *s_status;
static lv_obj_t *s_heard_line; /* the detail's, with the age */
static lv_obj_t *s_scroll; /* the list's scroller and, in it, its rows; or NULL */
static lv_obj_t *s_list;
static lv_obj_t *s_more;
static row_t *s_rows;      /* ROWS_MAX, from the heap */
static int s_row_count;
static int s_pressed = -1; /* the entry under the finger when it came down */
static int s_return_to = -1; /* the entry to come back to from its detail */
static lv_obj_t *s_sheet;
static lv_obj_t *s_channel_dot[sizeof CHANNELS / sizeof CHANNELS[0]];
static lv_obj_t *s_chip[4][SHOW_COUNT]; /* the filter's, by group */
static lv_point_precise_t s_arrow[25];

static bool stations_tab(void)
{
    return s_tab == TAB_STATIONS;
}

static int list_of_tab(void)
{
    return s_tab == TAB_REPEATERS ? LIST_REPEATERS : LIST_STATIONS;
}

static int64_t unix_now(void)
{
    return os_time_is_set() ? (int64_t)os_time_now() : 0;
}

/* ------------------------------------------------------------------- kept */

#define SETTINGS_FILE    "settings"
#define SETTINGS_VERSION 1
#define STATIONS_FILE    "stations"

static void settings_load(void)
{
    uint8_t b[4];
    s_channel = 0;
    s_sort[LIST_STATIONS] = SORT_RECENT;
    s_sort[LIST_REPEATERS] = SORT_NEAR;
    if (os_appdata_read(SETTINGS_FILE, b, sizeof b) == (int)sizeof b && b[0] == SETTINGS_VERSION) {
        s_channel = b[1] < CHANNEL_COUNT ? b[1] : 0;
        for (int i = 0; i < LISTS; i++) {
            s_sort[i] = b[2 + i] < SORT_COUNT ? b[2 + i] : s_sort[i];
        }
    }
}

static void settings_save(void)
{
    const uint8_t b[4] = {SETTINGS_VERSION, (uint8_t)s_channel, s_sort[LIST_STATIONS], s_sort[LIST_REPEATERS]};
    os_appdata_write(SETTINGS_FILE, b, sizeof b);
}

static void stations_load(void)
{
    uint8_t *b = malloc(APRS_FILE_MAX);
    if (!b) {
        return;
    }
    const int n = os_appdata_read(STATIONS_FILE, b, APRS_FILE_MAX);
    if (n > 0 && aprs_store_decode(s_store, b, (size_t)n, unix_now())) {
        s_map_old = aprs_store_expire(s_store, esp_timer_get_time(), unix_now(), -1);
        s_unsaved = s_map_old;
    }
    free(b);
}

/* At once for the first one heard, then every two minutes at most and when the
 * app closes: that is what a flat battery can lose. */
static void stations_save(bool now)
{
    const int64_t t = esp_timer_get_time();
    if (!s_unsaved || (!now && t < s_save_us)) {
        return;
    }
    aprs_store_date(s_store, t, unix_now());
    uint8_t *b = malloc(aprs_store_size(s_store));
    const bool ok = b && os_appdata_write(STATIONS_FILE, b, aprs_store_encode(s_store, b));
    free(b);
    s_save_us = t + (ok ? SAVE_US : RESAVE_US);
    s_unsaved = !ok;
    if (s_no_card == ok) {
        s_no_card = !ok;
        s_dirty = true;
    }
}
/* -------------------------------------------------------------- formatting */

/* v with `dec` decimals, three at most, trailing zeros dropped, the
 * language's decimal mark. What an app shows here stays under a million. */
static void fmt_num(double v, int dec, char *out, size_t cap)
{
    static const unsigned SCALE[] = {1, 10, 100, 1000};
    const unsigned scale = SCALE[dec];
    const double a = v < 0 ? -v : v;
    const unsigned x = (unsigned)((a < 999999 ? a : 999999) * scale + 0.5);
    const char *sign = v < 0 && x ? "-" : "";
    unsigned frac = x % scale;
    while (dec > 0 && frac % 10 == 0) {
        frac /= 10;
        dec--;
    }
    if (dec == 0) {
        snprintf(out, cap, "%s%u", sign, x / scale);
    } else {
        snprintf(out, cap, "%s%u%c%0*u", sign, x / scale, os_i18n_lang() == OS_LANG_EN ? '.' : ',', dec, frac);
    }
}

/* 433775000 -> "433,775 MHz" */
static void fmt_mhz(uint32_t hz, char *out, size_t cap)
{
    const uint32_t khz10 = (hz + 50) / 100;
    const int dec = khz10 % 10 ? 4 : 3; /* 439,9125 */
    snprintf(out, cap, "%u%c%0*u MHz", (unsigned)(hz / 1000000), os_i18n_lang() == OS_LANG_EN ? '.' : ',', dec,
        (unsigned)(dec == 4 ? khz10 % 10000 : khz10 % 10000 / 10));
}

/* -7600000 -> "-7,6 MHz" */
static void fmt_shift(int32_t hz, char *out, size_t cap)
{
    char n[16];
    fmt_num(hz / 1e6, 3, n, sizeof n);
    snprintf(out, cap, "%s%s MHz", hz > 0 ? "+" : "", n);
}

static void fmt_ago(int64_t s, char *out, size_t cap)
{
    if (s < 0) {
        snprintf(out, cap, "%s", T(T_AGO_UNKNOWN));
    } else if (s < 60) {
        snprintf(out, cap, T(T_AGO_S), (int)s);
    } else if (s < 3600) {
        snprintf(out, cap, T(T_AGO_M), (int)(s / 60));
    } else if (s < 86400) {
        snprintf(out, cap, T(T_AGO_H), (int)(s / 3600));
    } else {
        const int d = (int)(s / 86400);
        snprintf(out, cap, T(d == 1 ? T_AGO_DAY : T_AGO_D), d);
    }
}

static void fmt_dbm(int16_t x2, char *out, size_t cap)
{
    char n[16];
    fmt_num(x2 / 2.0, 0, n, sizeof n);
    snprintf(out, cap, "%s dBm", n);
}

static void fmt_km(double km, char *out, size_t cap)
{
    if (km < 1) {
        snprintf(out, cap, "%d" NBSP "m", (int)(km * 100 + 0.5) * 10);
        return;
    }
    char n[16];
    fmt_num(km, km < 9.95 ? 1 : 0, n, sizeof n);
    snprintf(out, cap, "%s" NBSP "km", n);
}

/* "10:42:07", or how long ago while the clock has not been set. */
static void fmt_time(int64_t us, char *out, size_t cap)
{
    const int64_t ago = (esp_timer_get_time() - us) / 1000000;
    fmt_ago(ago, out, cap);
    if (!os_time_is_set()) {
        return;
    }
    const long long epoch = (long long)os_time_now() - ago;
    char st[48];
    os_time_stamp(epoch, st, sizeof st);
    /* The stamp is the date, then the clock to the minute, "10:42" or
     * "10:42 AM"; time zones are whole minutes, so the seconds are UTC's. */
    const char *colon = strrchr(st, ':');
    if (!colon || strlen(colon) < 3) {
        return;
    }
    const char *from = colon;
    while (from > st && from[-1] != ' ') {
        from--;
    }
    snprintf(out, cap, "%.*s:%02d%s", (int)(colon + 3 - from), from, (int)(epoch % 60), colon + 3);
}

/* "40,4312° N, 3,6715° O" */
static void fmt_place(const aprs_saved_t *s, char *out, size_t cap)
{
    char a[16];
    char b[16];
    const char mark = os_i18n_lang() == OS_LANG_EN ? '.' : ',';
    const unsigned y = (unsigned)abs(s->lat_e6);
    const unsigned x = (unsigned)abs(s->lon_e6);
    snprintf(a, sizeof a, "%u%c%04u", (y + 50) / 1000000, mark, (y + 50) % 1000000 / 100);
    snprintf(b, sizeof b, "%u%c%04u", (x + 50) / 1000000, mark, (x + 50) % 1000000 / 100);
    snprintf(out, cap, "%s° %s, %s° %s", a, T(s->lat_e6 < 0 ? T_S : T_N), b, T(s->lon_e6 < 0 ? T_W : T_E));
}

/* --------------------------------------------------------- what an entry is */

static const aprs_saved_t *entry(int i)
{
    return &s_store->e[i].s;
}

static aprs_sym_t kind_of(const aprs_saved_t *s)
{
    if (s->repeater) {
        return APRS_SYM_REPEATER;
    }
    return s->code ? aprs_symbol(s->table, s->code) : APRS_SYM_STATION;
}

static const int KIND_T[APRS_SYM_COUNT] = {
    [APRS_SYM_STATION] = T_K_STATION, [APRS_SYM_CAR] = T_K_CAR, [APRS_SYM_TRUCK] = T_K_TRUCK,
    [APRS_SYM_MOTORBIKE] = T_K_MOTORBIKE, [APRS_SYM_BIKE] = T_K_BIKE, [APRS_SYM_PERSON] = T_K_PERSON,
    [APRS_SYM_HOUSE] = T_K_HOUSE, [APRS_SYM_BOAT] = T_K_BOAT, [APRS_SYM_AIRCRAFT] = T_K_AIRCRAFT,
    [APRS_SYM_BALLOON] = T_K_BALLOON, [APRS_SYM_WEATHER] = T_K_WEATHER, [APRS_SYM_DIGI] = T_K_DIGI,
    [APRS_SYM_IGATE] = T_K_IGATE, [APRS_SYM_REPEATER] = T_K_REPEATER,
};

static const char *kind_name(const aprs_saved_t *s)
{
    const aprs_sym_t k = kind_of(s);
    if (s->object && !s->repeater && (k == APRS_SYM_STATION || k == APRS_SYM_REPEATER)) {
        return T(T_K_OBJECT);
    }
    return T(KIND_T[k]);
}

static const char *kind_icon(const aprs_saved_t *s)
{
    if (s->object || s->repeater) {
        return AETHER_SYM_FLAG;
    }
    switch (kind_of(s)) {
    case APRS_SYM_CAR:
    case APRS_SYM_TRUCK:
    case APRS_SYM_MOTORBIKE: return AETHER_SYM_CAR;
    case APRS_SYM_BIKE:
    case APRS_SYM_PERSON: return AETHER_SYM_PERSON;
    case APRS_SYM_HOUSE: return AETHER_SYM_HOME;
    case APRS_SYM_BOAT: return AETHER_SYM_BOAT;
    case APRS_SYM_AIRCRAFT:
    case APRS_SYM_BALLOON: return AETHER_SYM_AIRPLANE;
    case APRS_SYM_WEATHER: return AETHER_SYM_CLOUD;
    default: return AETHER_SYM_NODES;
    }
}

static os_map_symbol_t map_symbol(const aprs_saved_t *s)
{
    if (s->object || s->repeater) {
        return OS_MAP_FLAG;
    }
    switch (kind_of(s)) {
    case APRS_SYM_CAR:
    case APRS_SYM_TRUCK:
    case APRS_SYM_MOTORBIKE: return OS_MAP_CAR;
    case APRS_SYM_BIKE:
    case APRS_SYM_PERSON: return OS_MAP_PERSON;
    case APRS_SYM_HOUSE: return OS_MAP_HOUSE;
    case APRS_SYM_BOAT: return OS_MAP_BOAT;
    case APRS_SYM_AIRCRAFT:
    case APRS_SYM_BALLOON: return OS_MAP_AIRCRAFT;
    case APRS_SYM_WEATHER: return OS_MAP_WEATHER;
    default: return OS_MAP_ANTENNA;
    }
}

static const char *mode_name(const aprs_saved_t *s)
{
    static const char *const NAMES[] = {NULL, "FM", "D-Star", "DMR", "C4FM", "NXDN", "P25", "M17", "TETRA"};
    return s->mode < sizeof NAMES / sizeof NAMES[0] ? NAMES[s->mode] : NULL;
}

static void tone_text(const aprs_saved_t *s, char *out, size_t cap)
{
    char n[16];
    switch (s->tone) {
    case APRS_TONE_OFF: snprintf(out, cap, "%s", T(T_TONE_NONE)); break;
    case APRS_TONE_CTCSS:
        fmt_num(s->tone_x10 / 10.0, 1, n, sizeof n);
        snprintf(out, cap, "%s Hz", n);
        break;
    case APRS_TONE_DCS: snprintf(out, cap, "DCS %03u", s->tone_x10); break;
    case APRS_TONE_1750: snprintf(out, cap, "1750 Hz"); break;
    default: snprintf(out, cap, "%s", T(T_NOT_SAID)); break;
    }
}

/* ------------------------------------------------------------ where they are */

#define RAD 0.017453292519943295

static double distance_km(const aprs_saved_t *s)
{
    if (s_here.state != OS_LOCATION_FIX || !(s->has & APRS_HAS_POS)) {
        return -1;
    }
    const double la = s_here.lat * RAD;
    const double lb = s->lat_e6 / 1e6 * RAD;
    const double dy = sin((lb - la) / 2);
    const double dx = sin((s->lon_e6 / 1e6 - s_here.lon) * RAD / 2);
    const double h = dy * dy + cos(la) * cos(lb) * dx * dx;
    return 2 * 6371.0 * atan2(sqrt(h), sqrt(1 - h > 0 ? 1 - h : 0));
}

/* Degrees from north, clockwise. */
static double bearing(const aprs_saved_t *s)
{
    const double la = s_here.lat * RAD;
    const double lb = s->lat_e6 / 1e6 * RAD;
    const double d = (s->lon_e6 / 1e6 - s_here.lon) * RAD;
    const double b = atan2(sin(d) * cos(lb), cos(la) * sin(lb) - sin(la) * cos(lb) * cos(d)) / RAD;
    return b < 0 ? b + 360 : b;
}

/* "1,9 km NE", or nothing while either place is not known. */
static void where_text(const aprs_saved_t *s, char *out, size_t cap)
{
    static const int DIR_T[8] = {T_N, T_NE, T_E, T_SE, T_S, T_SW, T_W, T_NW};
    const double km = distance_km(s);
    out[0] = '\0';
    if (km >= 0) {
        fmt_km(km, out, cap);
        const size_t n = strlen(out);
        snprintf(out + n, cap - n, NBSP "%s", T(DIR_T[(int)((bearing(s) + 22.5) / 45) % 8]));
    }
}

/* ------------------------------------------------------------------- Maps */

/* An object's id is its name after a '*', which no callsign has. */
static void map_id(const aprs_saved_t *s, char *out, size_t cap)
{
    snprintf(out, cap, "%s%s", s->object ? "*" : "", s->name);
}

static int map_find(const char *id)
{
    return aprs_store_find(s_store, id[0] == '*' ? id + 1 : id, id[0] == '*');
}

/* Everything with a position, as Maps shows it. False when it was not kept. */
static bool map_put(void)
{
    if (!s_map_old) {
        return true;
    }
    os_map_point_t *all = calloc(APRS_ENTRIES_MAX, sizeof *all);
    if (!all) {
        return false;
    }
    aprs_store_date(s_store, esp_timer_get_time(), unix_now());
    size_t n = 0;
    for (int i = 0; i < s_store->slots; i++) {
        const aprs_saved_t *s = entry(i);
        if (!s_store->e[i].used || !(s->has & APRS_HAS_POS)) {
            continue;
        }
        os_map_point_t *p = &all[n++];
        char a[32];
        char b[24];
        map_id(s, p->id, sizeof p->id);
        snprintf(p->name, sizeof p->name, "%s", s->name);
        snprintf(p->kind, sizeof p->kind, "%s", kind_name(s));
        if (s->via[0]) {
            snprintf(p->via, sizeof p->via, T(T_VIA), s->via);
        }
        if (s->repeater) {
            fmt_mhz(s->freq_hz, a, sizeof a);
            snprintf(p->detail, sizeof p->detail, "%s", a);
            if (s->has & APRS_HAS_SHIFT && s->shift_hz) {
                fmt_shift(s->shift_hz, a, sizeof a);
                snprintf(p->detail + strlen(p->detail), sizeof p->detail - strlen(p->detail), " · %s", a);
            }
            if (s->tone) {
                tone_text(s, a, sizeof a);
                snprintf(p->detail + strlen(p->detail), sizeof p->detail - strlen(p->detail), " · %s", a);
            }
        } else {
            fmt_dbm(s->rssi_x2, b, sizeof b);
            snprintf(p->detail, sizeof p->detail, "%s%s%.60s", b, s->comment[0] ? " · " : "", s->comment);
        }
        p->lat = s->lat_e6 / 1e6;
        p->lon = s->lon_e6 / 1e6;
        p->heard = s->unsure ? 0 : s->heard;
        p->symbol = map_symbol(s);
    }
    const bool ok = os_map_put(all, n, sizeof *all) >= 0;
    free(all);
    s_map_old = !ok;
    return ok;
}

static bool any_position(void)
{
    for (int i = 0; i < s_store->slots; i++) {
        if (s_store->e[i].used && (entry(i)->has & APRS_HAS_POS)) {
            return true;
        }
    }
    return false;
}

/* ------------------------------------------------------------------ radio */

static void radio_close(void)
{
    if (s_sess) {
        os_rf_close(s_sess);
        os_chip_release((os_chip_t)s_info.os_chip, OWNER);
        s_sess = NULL;
    }
}

static void radio_open(void)
{
    radio_close();
    s_radio = -1;
    s_radio_count = os_rf_count();
    for (int i = 0; i < s_radio_count && s_radio < 0; i++) {
        memset(&s_info, 0, sizeof s_info);
        s_info.size = sizeof s_info;
        if (os_rf_info(i, &s_info) && (s_info.modes & OS_RF_LORA)) {
            s_radio = i;
        }
    }
    if (s_radio < 0) {
        return;
    }
    os_rf_cfg_t cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.size = sizeof cfg;
    cfg.mode = OS_RF_LORA;
    cfg.freq_hz = CHANNELS[s_channel].freq_hz;
    cfg.bw_hz = BW_HZ;
    cfg.sync[0] = SYNC_WORD;
    cfg.sync_bits = 8;
    cfg.lora_sfs = (uint16_t)(1u << CHANNELS[s_channel].sf);
    if (os_rf_open(s_radio, &cfg, &s_sess) == OS_RF_OK) {
        os_chip_claim((os_chip_t)s_info.os_chip, OWNER, false);
    } else {
        s_sess = NULL;
        s_reopen_us = esp_timer_get_time() + 2000000; /* another job has it: try again */
    }
}

static void heard(const os_rf_rec_t *rec, const uint8_t *raw, size_t len)
{
    heard_t *h = &s_heard[s_heard_head];
    if (!len || len > sizeof h->raw) {
        return;
    }
    s_heard_head = (s_heard_head + 1) % FRAMES_MAX;
    s_heard_count += s_heard_count < FRAMES_MAX;
    h->t_us = rec->t_us;
    h->rssi_x2 = rec->rssi_x2;
    h->snr_x4 = rec->snr_x4;
    h->len = (uint8_t)len;
    memcpy(h->raw, raw, len);
    s_dirty = s_dirty || s_tab == TAB_FRAMES;

    aprs_packet_t p;
    if (!aprs_parse(raw, len, &p)) {
        return;
    }
    const aprs_heard_t how = {.us = rec->t_us, .unix = unix_now(), .rssi_x2 = rec->rssi_x2, .snr_x4 = rec->snr_x4};
    const int i = aprs_store_add(s_store, &p, &how, s_detail);
    if (s_detail >= 0 && !s_store->e[s_detail].used) {
        s_detail = -1; /* announced as gone while it was being looked at */
        s_dirty = true;
    }
    s_dirty = s_dirty || (i >= 0 && i == s_detail);
    s_map_old = true;
    s_unsaved = true;
}

static void radio_tick(void)
{
    static uint8_t buf[256];
    const int64_t now = esp_timer_get_time();
    for (int n = 0; s_sess && n < 32; n++) {
        os_rf_rec_t rec;
        memset(&rec, 0, sizeof rec);
        rec.size = sizeof rec;
        if (!os_rf_read(s_sess, &rec, buf, sizeof buf, 0)) {
            break;
        }
        if (rec.type == OS_RF_REC_LORA) {
            heard(&rec, buf, rec.bytes);
        } else if (rec.type == OS_RF_REC_STOPPED) {
            radio_close();
            s_reopen_us = now + 2000000;
        }
    }
    if (os_rf_count() != s_radio_count && !s_reopen_us) {
        s_reopen_us = now + 1000000;
    }
    if (s_reopen_us && now > s_reopen_us) {
        s_reopen_us = 0;
        radio_open();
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
    return o;
}

static lv_obj_t *text(lv_obj_t *parent, const char *s, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), LV_PART_MAIN);
    lv_label_set_text(l, s);
    return l;
}

static lv_obj_t *wrap_text(lv_obj_t *parent, const char *s, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = text(parent, s, font, colour);
    lv_obj_set_width(l, lv_pct(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    return l;
}

/* A transparent container that lays its children out and takes no touches. */
static lv_obj_t *flex(lv_obj_t *parent, lv_flex_flow_t flow, int gap)
{
    lv_obj_t *o = box(parent, 0, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_clickable(o, false);
    lv_obj_set_width(o, lv_pct(100));
    lv_obj_set_height(o, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(o, flow);
    lv_obj_set_style_pad_row(o, gap, LV_PART_MAIN);
    lv_obj_set_style_pad_column(o, gap, LV_PART_MAIN);
    return o;
}

static lv_obj_t *card(lv_obj_t *parent)
{
    lv_obj_t *c = box(parent, C_CARD, 16);
    lv_obj_set_clickable(c, false);
    lv_obj_set_width(c, lv_pct(100));
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(c, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_row(c, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    return c;
}

static void group(lv_obj_t *parent, const char *s)
{
    lv_obj_t *l = text(parent, s, &aether_font_20, C_DIM);
    lv_obj_set_style_pad_top(l, 16, LV_PART_MAIN);
}

typedef enum {
    A_TAB, A_ENTRY, A_SETTINGS, A_CHANNEL, A_FILTER, A_ORDER, A_SORT, A_SHOW, A_DIRECT, A_BAND, A_MODE, A_CLEAR,
    A_MAP, A_MAP_ONE, A_FORGET, A_FORGET_YES, A_CLOSE
} action_t;

#define ACT(a, v) ((void *)(uintptr_t)(((uintptr_t)(a) << 16) | (uintptr_t)(v)))

static void act_cb(lv_event_t *e);

static lv_obj_t *chip(lv_obj_t *parent, const char *label, action_t a, int v, bool active)
{
    lv_obj_t *c = lv_button_create(parent);
    lv_obj_set_style_bg_color(c, lv_color_hex(active ? C_ACCENT : C_BTN), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(c, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(c, OS_CHIP_H / 2, LV_PART_MAIN);
    lv_obj_set_style_min_height(c, OS_CHIP_H, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(c, 24, LV_PART_MAIN);
    lv_obj_set_ext_click_area(c, OS_CHIP_EXT);
    lv_obj_add_event_cb(c, act_cb, LV_EVENT_CLICKED, ACT(a, v));
    lv_obj_center(text(c, label, &aether_font_26, active ? C_DARK : C_TEXT));
    return c;
}

static void chip_paint(lv_obj_t *c, bool active)
{
    lv_obj_set_style_bg_color(c, lv_color_hex(active ? C_ACCENT : C_BTN), LV_PART_MAIN);
    lv_obj_set_style_text_color(lv_obj_get_child(c, 0), lv_color_hex(active ? C_DARK : C_TEXT), LV_PART_MAIN);
}

static lv_obj_t *chips(lv_obj_t *parent)
{
    lv_obj_t *r = flex(parent, LV_FLEX_FLOW_ROW_WRAP, OS_CHIP_GAP);
    lv_obj_set_style_pad_ver(r, OS_CHIP_EXT, LV_PART_MAIN);
    return r;
}

/* A label and its value, side by side. */
static void pair(lv_obj_t *parent, const char *k, const char *v)
{
    lv_obj_t *r = flex(parent, LV_FLEX_FLOW_ROW, 16);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    text(r, k, &aether_font_20, C_DIM);
    lv_obj_t *l = text(r, v, &aether_font_26, C_TEXT);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_set_flex_grow(l, 1);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
}

static lv_obj_t *scroller(lv_obj_t *parent)
{
    lv_obj_t *o = flex(parent, LV_FLEX_FLOW_COLUMN, OS_TOUCH_GAP);
    lv_obj_set_clickable(o, true);
    lv_obj_set_scrollable(o, true);
    lv_obj_set_scroll_dir(o, LV_DIR_VER);
    lv_obj_set_flex_grow(o, 1);
    lv_obj_set_height(o, lv_pct(100));
    return o;
}

static lv_obj_t *wide_button(lv_obj_t *parent, const char *label, uint32_t bg, uint32_t fg, action_t a)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(b, 16, LV_PART_MAIN);
    lv_obj_set_size(b, lv_pct(100), OS_ROW_MIN);
    lv_obj_add_event_cb(b, act_cb, LV_EVENT_CLICKED, ACT(a, 0));
    lv_obj_center(text(b, label, &aether_font_26, fg));
    return b;
}

/* A symbol on a square of its colour. Returns the symbol's label. */
static lv_obj_t *tile(lv_obj_t *parent, const char *sym, int side, uint32_t bg)
{
    lv_obj_t *o = box(parent, bg, side / 4);
    lv_obj_set_clickable(o, false);
    lv_obj_set_size(o, side, side);
    lv_obj_t *l = text(o, sym, side >= 64 ? &aether_icons_40 : &aether_icons_28, C_DARK);
    lv_obj_center(l);
    return l;
}

static void set_text(lv_obj_t *l, const char *s)
{
    if (strcmp(lv_label_get_text(l), s) != 0) {
        lv_label_set_text(l, s);
    }
}

/* Joins with " · " what there is to join. */
static void join(char *out, size_t cap, const char *s)
{
    const size_t n = strlen(out);
    if (s[0]) {
        snprintf(out + n, cap - n, "%s%s", n ? " · " : "", s);
    }
}

/* -------------------------------------------------------- filter and order */

static bool passes_show(const aprs_saved_t *s, show_t show)
{
    const aprs_sym_t k = kind_of(s);
    if (show == SHOW_ALL || show == SHOW_REPEATER) {
        return show == SHOW_ALL || s->repeater;
    }
    if (show == SHOW_OBJECT || s->object || s->repeater) {
        return show == SHOW_OBJECT && s->object && !s->repeater;
    }
    switch (k) {
    case APRS_SYM_DIGI:
    case APRS_SYM_IGATE: return show == SHOW_DIGI;
    case APRS_SYM_WEATHER: return show == SHOW_WEATHER;
    case APRS_SYM_STATION:
    case APRS_SYM_HOUSE: return show == SHOW_FIXED;
    default: return show == SHOW_MOVING;
    }
}

static bool passes_band(const aprs_saved_t *s, band_t b)
{
    const uint32_t mhz = s->freq_hz / 1000000;
    band_t is = BAND_OTHER;
    if (mhz >= 144 && mhz < 148) {
        is = BAND_2M;
    } else if (mhz >= 420 && mhz < 450) {
        is = BAND_70CM;
    }
    return b == BAND_ALL || b == is;
}

static bool passes_mode(const aprs_saved_t *s, mode_t_ m)
{
    return m == MODE_ALL || (m == MODE_FM ? s->mode == APRS_MODE_FM : s->mode > APRS_MODE_FM);
}

static bool filtering(void)
{
    return stations_tab() ? s_show != SHOW_ALL || s_direct : s_band != BAND_ALL || s_mode != MODE_ALL;
}

static bool passes(const aprs_saved_t *s)
{
    if (stations_tab()) {
        return passes_show(s, s_show) && (!s_direct || !s->via[0]);
    }
    return s->repeater && passes_band(s, s_band) && passes_mode(s, s_mode);
}

/* The order asked for, or the most recent while the distance is not known. */
static sort_t sort_now(void)
{
    const sort_t s = (sort_t)s_sort[list_of_tab()];
    return s == SORT_NEAR && s_here.state != OS_LOCATION_FIX ? SORT_RECENT : s;
}

static int cmp_num(double x, double y)
{
    return (x > y) - (x < y);
}

static int cmp_entries(const void *pa, const void *pb)
{
    const int ia = *(const uint16_t *)pa;
    const int ib = *(const uint16_t *)pb;
    const aprs_saved_t *x = entry(ia);
    const aprs_saved_t *y = entry(ib);
    int c = 0;
    switch (sort_now()) {
    case SORT_NEAR: c = cmp_num(s_km[ia] < 0 ? 1e9 : s_km[ia], s_km[ib] < 0 ? 1e9 : s_km[ib]); break;
    case SORT_SIGNAL: c = y->rssi_x2 - x->rssi_x2; break;
    case SORT_COUNTS: c = cmp_num(y->count, x->count); break;
    case SORT_NAME: c = strcmp(x->name, y->name); break;
    case SORT_FREQ: c = cmp_num(x->freq_hz, y->freq_hz); break;
    default: break;
    }
    if (!c) { /* the last heard first, an unknown date after all */
        c = cmp_num(s_age[ia] < 0 ? 1e12 : (double)s_age[ia], s_age[ib] < 0 ? 1e12 : (double)s_age[ib]);
    }
    return c ? c : ia - ib;
}

/* Which entries are shown and where: worked out again every few seconds, or
 * at once when asked, so that rows do not move under the finger with every
 * packet. */
static void order_entries(bool now)
{
    const int64_t t = esp_timer_get_time();
    if (!now && t - s_ordered_us < REORDER_US) {
        return;
    }
    s_ordered_us = t;
    s_shown = 0;
    const int64_t u = unix_now();
    for (int i = 0; i < s_store->slots; i++) {
        if (s_store->e[i].used && passes(entry(i))) {
            s_km[i] = distance_km(entry(i));
            s_age[i] = aprs_store_age(&s_store->e[i], t, u);
            s_order[s_shown++] = (uint16_t)i;
        }
    }
    qsort(s_order, (size_t)s_shown, sizeof s_order[0], cmp_entries);
}

/* --------------------------------------------------------------- the texts */

static int total(void)
{
    return aprs_store_count(s_store, false) + aprs_store_count(s_store, true);
}

static void status_text(char *out, size_t cap)
{
    if (s_tab == TAB_REPEATERS) {
        static const int BY_T[SORT_COUNT] = {T_ST_RECENT, T_ST_NEAR, T_ST_SIGNAL, T_ST_RECENT, T_ST_NAME, T_ST_FREQ};
        snprintf(out, cap, "%s · %s", T(T_ON_AIR), T(BY_T[sort_now()]));
        return;
    }
    if (!s_sess) {
        snprintf(out, cap, "%s", T(T_NO_RADIO));
        return;
    }
    char mhz[24];
    fmt_mhz(CHANNELS[s_channel].freq_hz, mhz, sizeof mhz);
    snprintf(out, cap, "%s · %s · SF%u", s_info.name, mhz, CHANNELS[s_channel].sf);
    if (!stations_tab()) {
        return;
    }
    const int n = total();
    char count[48] = "";
    if (filtering()) {
        snprintf(count, sizeof count, T(T_SHOWN), s_shown, n);
    } else if (n) {
        snprintf(count, sizeof count, T(n == 1 ? T_STATION : T_STATIONS), n);
    }
    join(out, cap, count);
}

static int64_t age_of(int i)
{
    return aprs_store_age(&s_store->e[i], esp_timer_get_time(), unix_now());
}

static void row_texts(int i, char *title, char *sub, char *right, size_t cap)
{
    const aprs_saved_t *s = entry(i);
    char where[32];
    char ago[32];
    where_text(s, where, sizeof where);
    fmt_ago(age_of(i), ago, sizeof ago);
    sub[0] = '\0';
    if (s_tab == TAB_REPEATERS) {
        fmt_mhz(s->freq_hz, title, cap);
        if (!(s->has & APRS_HAS_FREQ) || strncmp(title, s->name, 3) != 0) {
            join(sub, cap, s->name);
        }
        join(sub, cap, mode_name(s) ? mode_name(s) : "");
        join(sub, cap, where);
        right[0] = '\0';
        if (s->has & APRS_HAS_SHIFT) {
            if (s->shift_hz) {
                fmt_shift(s->shift_hz, right, cap);
            } else {
                snprintf(right, cap, "%s", T(T_SIMPLEX));
            }
        }
        return;
    }
    snprintf(title, cap, "%s", s->name);
    snprintf(sub, cap, "%s", kind_name(s));
    if (s->repeater) {
        char mhz[24];
        fmt_mhz(s->freq_hz, mhz, sizeof mhz);
        snprintf(sub + strlen(sub), cap - strlen(sub), " %s", mhz);
    }
    if (s->has & APRS_HAS_TEMP) {
        char n[16];
        char t[24];
        fmt_num(s->temp_c, 1, n, sizeof n);
        snprintf(t, sizeof t, "%s" NBSP "°C", n);
        join(sub, cap, t);
    }
    /* Upright they take a line of their own: left to wrap, a line would break
     * inside "1,9 km". */
    char at[72] = "";
    join(at, sizeof at, where);
    join(at, sizeof at, ago);
    if (s_wide) {
        join(sub, cap, at);
    } else {
        snprintf(sub + strlen(sub), cap - strlen(sub), "\n%s", at);
    }
    fmt_dbm(s->rssi_x2, right, cap);
}

/* ------------------------------------------------------------------- rows */

static void row_create(row_t *r, int slot)
{
    lv_obj_t *row = lv_button_create(s_list);
    lv_obj_set_style_bg_color(row, lv_color_hex(C_CARD), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(row, 16, LV_PART_MAIN);
    lv_obj_set_width(row, lv_pct(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(row, OS_ROW_MIN, LV_PART_MAIN);
    lv_obj_set_style_pad_left(row, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_right(row, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(row, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_column(row, 16, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_add_event_cb(row, act_cb, LV_EVENT_PRESSED, ACT(A_ENTRY, slot));
    lv_obj_add_event_cb(row, act_cb, LV_EVENT_CLICKED, ACT(A_ENTRY, slot));

    r->icon = tile(row, "", 56, C_ACCENT);
    lv_obj_t *mid = flex(row, LV_FLEX_FLOW_COLUMN, 4);
    lv_obj_set_width(mid, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(mid, 1);
    r->title = text(mid, "", &aether_font_26, C_TEXT);
    lv_obj_set_width(r->title, lv_pct(100));
    lv_label_set_long_mode(r->title, LV_LABEL_LONG_DOT);
    r->sub = wrap_text(mid, "", &aether_font_20, C_DIM);

    lv_obj_t *right = flex(row, LV_FLEX_FLOW_COLUMN, 4);
    lv_obj_set_width(right, LV_SIZE_CONTENT);
    lv_obj_set_flex_align(right, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    r->right = text(right, "", &aether_font_26, C_TEXT);
    r->state = text(right, "", &aether_font_20, C_DIM);
    r->row = row;
    r->entry = -1;
}

static void row_fill(row_t *r, int i)
{
    const aprs_saved_t *s = entry(i);
    char title[160];
    char sub[160];
    char right[160];
    row_texts(i, title, sub, right, sizeof sub);
    r->entry = i;
    set_text(r->icon, kind_icon(s));
    set_text(r->title, title);
    set_text(r->sub, sub);
    set_text(r->right, right);
    if (s_tab == TAB_REPEATERS) {
        fmt_ago(age_of(i), sub, sizeof sub);
    } else if (s->via[0]) {
        snprintf(sub, sizeof sub, T(T_VIA), s->via);
    } else {
        snprintf(sub, sizeof sub, "%s", T(T_DIRECT));
    }
    const bool direct = s_tab != TAB_REPEATERS && !s->via[0];
    if (strcmp(lv_label_get_text(r->state), sub) != 0) {
        lv_label_set_text(r->state, sub);
        lv_obj_set_style_text_color(r->state, lv_color_hex(direct ? C_DIRECT : C_DIM), LV_PART_MAIN);
    }
}

/* The rows brought up to date, one for each entry shown. */
static void list_fill(void)
{
    const int n = s_shown < ROWS_MAX ? s_shown : ROWS_MAX;
    while (s_row_count > n) {
        lv_obj_delete(s_rows[--s_row_count].row);
    }
    for (int i = 0; i < n; i++) {
        if (i == s_row_count) {
            row_create(&s_rows[s_row_count++], i);
        }
        row_fill(&s_rows[i], s_order[i]);
    }
    char s[96] = "";
    if (s_shown > n) {
        snprintf(s, sizeof s, T(T_MORE), s_shown - n);
    }
    set_text(s_more, s);
    lv_obj_set_hidden(s_more, !s[0]);
}

/* What can be done with the list, each on its chip. */
static void list_chips(lv_obj_t *r)
{
    static const int SORT_T[SORT_COUNT] = {T_RECENT, T_NEAR, T_SIGNAL, T_BEACONS, T_NAME, T_FREQUENCY};
    static const int SHOW_T[SHOW_COUNT] = {T_ALL, T_F_MOVING, T_F_FIXED, T_F_DIGIS, T_F_WEATHER, T_TAB_REPEATERS,
        T_F_OBJECTS};
    static const char *const BAND_S[BAND_COUNT] = {"", "2 m", "70 cm", ""};
    const int n = stations_tab() ? total() : aprs_store_count(s_store, true);
    const sort_t usual = stations_tab() ? SORT_RECENT : SORT_NEAR;
    const sort_t by = (sort_t)s_sort[list_of_tab()];
    lv_obj_t *c[4];
    int k = 0;
    if (stations_tab()) {
        c[k++] = chip(r, T(T_SETTINGS), A_SETTINGS, 0, false);
    } else if (n && any_position()) {
        c[k++] = chip(r, T(T_MAP), A_MAP, 0, false);
    }
    if (n) {
        const char *on = NULL;
        if (stations_tab()) {
            if (s_show != SHOW_ALL) {
                on = T(SHOW_T[s_show]);
            } else if (s_direct) {
                on = T(T_DIRECT);
            }
        } else if (s_band != BAND_ALL) {
            on = s_band == BAND_OTHER ? T(T_F_OTHER) : BAND_S[s_band];
        } else if (s_mode != MODE_ALL) {
            on = s_mode == MODE_FM ? "FM" : T(T_F_DIGITAL);
        }
        c[k++] = chip(r, on ? on : T(T_FILTER), A_FILTER, 0, on != NULL);
        c[k++] = chip(r, by == usual ? T(T_SORT) : T(SORT_T[by]), A_ORDER, 0, by != usual);
        if (stations_tab() && any_position()) {
            c[k++] = chip(r, T(T_MAP), A_MAP, 0, false);
        }
    }
    for (int i = 0; i < k; i++) {
        lv_obj_set_style_pad_hor(c[i], k > 3 ? 12 : 16, LV_PART_MAIN); /* four fit in a row */
    }
}

/* ------------------------------------------------------------------- tabs */

static void centred(lv_obj_t *parent, const char *s, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = wrap_text(parent, s, font, colour);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
}

static void build_empty(lv_obj_t *list)
{
    lv_obj_t *c = flex(list, LV_FLEX_FLOW_COLUMN, 24);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_top(c, s_wide ? 16 : 160, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(c, 24, LV_PART_MAIN);
    text(c, AETHER_SYM_NODES, &aether_icons_40, C_ACCENT);
    char s[96];
    char mhz[24];
    fmt_mhz(CHANNELS[s_channel].freq_hz, mhz, sizeof mhz);
    snprintf(s, sizeof s, T(T_LISTENING), mhz);
    centred(c, s, &aether_font_32, C_TEXT);
    centred(c, T(T_LISTENING_SUB), &aether_font_26, C_DIM);
    centred(c, T(T_ANTENNA), &aether_font_26, C_DIM);
}

static void build_entries(lv_obj_t *page)
{
    lv_obj_t *list = scroller(page);
    const bool rep = s_tab == TAB_REPEATERS;
    const int n = rep ? aprs_store_count(s_store, true) : total();
    if (n == 0 && !rep) {
        build_empty(list);
        return;
    }
    if (n == 0) {
        lv_obj_t *c = card(list);
        wrap_text(c, T(T_REP_NONE), &aether_font_26, C_TEXT);
        wrap_text(c, T(T_REP_NOTE), &aether_font_20, C_DIM);
        return;
    }
    if (s_shown == 0) {
        lv_obj_t *c = card(list);
        wrap_text(c, T(T_F_NONE), &aether_font_26, C_TEXT);
        chip(chips(c), T(T_F_CLEAR), A_CLEAR, 0, false);
        return;
    }
    s_scroll = list;
    s_list = flex(list, LV_FLEX_FLOW_COLUMN, OS_TOUCH_GAP);
    s_more = wrap_text(list, "", &aether_font_20, C_DIM);
    list_fill();
    if (rep) {
        wrap_text(list, T(T_REP_NOTE), &aether_font_20, C_DIM);
    }
    if (s_here.state == OS_LOCATION_OFF) {
        wrap_text(list, T(T_LOCATION_OFF), &aether_font_20, C_DIM);
    }
    if (s_return_to >= 0) {
        lv_obj_update_layout(list);
        int y = 0;
        for (int i = 0; i < s_row_count && s_rows[i].entry != s_return_to; i++) {
            y += lv_obj_get_height(s_rows[i].row) + OS_TOUCH_GAP;
        }
        y -= lv_obj_get_height(list) / 3;
        lv_obj_scroll_to_y(list, y > 0 ? y : 0, LV_ANIM_OFF);
    }
    s_return_to = -1;
}

static void frame_card(lv_obj_t *list, const heard_t *h)
{
    aprs_packet_t p;
    const bool ok = aprs_parse(h->raw, h->len, &p);
    lv_obj_t *c = card(list);
    lv_obj_set_style_pad_all(c, 16, LV_PART_MAIN);
    lv_obj_t *r = flex(c, LV_FLEX_FLOW_ROW, 16);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    char s[300];
    snprintf(s, sizeof s, "%s", ok ? p.from : T(T_NOT_APRS));
    if (ok && p.kind == APRS_OBJECT) {
        join(s, sizeof s, p.name);
    }
    text(r, s, &aether_font_26, ok ? C_TEXT : C_WARN);
    fmt_time(h->t_us, s, sizeof s);
    text(r, s, &aether_font_20, C_DIM);

    char a[48];
    s[0] = '\0';
    if (ok) {
        snprintf(a, sizeof a, T(T_VIA), p.relay);
        join(s, sizeof s, p.relay[0] ? a : T(T_DIRECT));
    }
    fmt_dbm(h->rssi_x2, a, sizeof a);
    join(s, sizeof s, a);
    char n[16];
    fmt_num(h->snr_x4 / 4.0, 1, n, sizeof n);
    snprintf(a, sizeof a, "SNR %s dB", n);
    join(s, sizeof s, a);
    wrap_text(c, s, &aether_font_20, C_DIM);
    aprs_text(h->raw, h->len, s, sizeof s);
    wrap_text(c, s, &aether_font_20, C_DIM);
}

static void build_frames(lv_obj_t *page)
{
    lv_obj_t *list = scroller(page);
    if (s_heard_count == 0) {
        lv_obj_t *c = card(list);
        wrap_text(c, T(T_FRAMES_SUB), &aether_font_26, C_TEXT);
        wrap_text(c, T(T_FRAMES_SESSION), &aether_font_20, C_DIM);
        return;
    }
    for (int k = 0; k < s_heard_count; k++) {
        frame_card(list, &s_heard[(s_heard_head - 1 - k + FRAMES_MAX) % FRAMES_MAX]);
    }
}

/* ------------------------------------------------------------------ sheets */

static void sheet_gone(lv_event_t *e)
{
    (void)e;
    s_sheet = NULL;
}

static lv_obj_t *sheet_open(int heading)
{
    lv_obj_t *c = os_modal_open(OS_MODAL_SHEET);
    s_sheet = c; /* after the open: it closes the one before */
    lv_obj_add_event_cb(c, sheet_gone, LV_EVENT_DELETE, NULL);
    text(c, T(heading), &aether_font_26, C_TEXT);
    return c;
}

/* A sheet can fill the screen, with no edge left to tap outside it. */
static void close_button(lv_obj_t *c)
{
    wide_button(c, T(T_CLOSE), C_BTN, C_TEXT, A_CLOSE);
}

static void channel_paint(void)
{
    for (int i = 0; i < CHANNEL_COUNT; i++) {
        const bool on = s_channel == i;
        lv_obj_set_style_border_color(s_channel_dot[i], lv_color_hex(on ? C_ACCENT : C_DIM), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(lv_obj_get_child(s_channel_dot[i], 0), on ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
    }
}

static void settings_open(void)
{
    lv_obj_t *c = sheet_open(T_SETTINGS);
    text(c, T(T_CHANNEL), &aether_font_20, C_DIM);
    for (int i = 0; i < CHANNEL_COUNT; i++) {
        lv_obj_t *r = flex(c, LV_FLEX_FLOW_ROW, 20);
        lv_obj_set_clickable(r, true);
        lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_min_height(r, OS_ROW_MIN, LV_PART_MAIN);
        lv_obj_add_event_cb(r, act_cb, LV_EVENT_CLICKED, ACT(A_CHANNEL, i));
        lv_obj_t *dot = box(r, 0, 18);
        lv_obj_set_clickable(dot, false);
        lv_obj_set_style_bg_opa(dot, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(dot, 4, LV_PART_MAIN);
        lv_obj_set_size(dot, 36, 36);
        lv_obj_t *in = box(dot, C_ACCENT, 9);
        lv_obj_set_clickable(in, false);
        lv_obj_set_size(in, 18, 18);
        lv_obj_center(in);
        s_channel_dot[i] = dot;
        lv_obj_t *col = flex(r, LV_FLEX_FLOW_COLUMN, 4);
        lv_obj_set_width(col, LV_SIZE_CONTENT);
        lv_obj_set_flex_grow(col, 1);
        char s[96];
        char mhz[24];
        fmt_mhz(CHANNELS[i].freq_hz, mhz, sizeof mhz);
        snprintf(s, sizeof s, "%s · %s", T(CHANNELS[i].name), mhz);
        wrap_text(col, s, &aether_font_26, C_TEXT);
        snprintf(s, sizeof s, "SF%u · 125 kHz", CHANNELS[i].sf);
        text(col, s, &aether_font_20, C_DIM);
    }
    channel_paint();
    wrap_text(c, T(T_PAUSES_MESH), &aether_font_20, C_DIM);
    group(c, T(T_KEPT));
    char s[64];
    snprintf(s, sizeof s, "%d", aprs_store_count(s_store, false));
    pair(c, T(T_TAB_STATIONS), s);
    snprintf(s, sizeof s, "%d", aprs_store_count(s_store, true));
    pair(c, T(T_TAB_REPEATERS), s);
    snprintf(s, sizeof s, T(T_EXPIRE_V), APRS_KEEP_DAYS);
    pair(c, T(T_EXPIRE), s);
    if (s_no_card) {
        wrap_text(c, T(T_NO_CARD), &aether_font_20, C_WARN);
    }
    if (total()) {
        wide_button(c, T(T_FORGET), C_DANGER_BG, C_DANGER, A_FORGET);
    }
    close_button(c);
}

/* A question or a notice in the middle of the screen. */
static lv_obj_t *notice(int heading, int body)
{
    lv_obj_t *c = os_modal_open(OS_MODAL_CENTRE);
    s_sheet = c;
    lv_obj_add_event_cb(c, sheet_gone, LV_EVENT_DELETE, NULL);
    wrap_text(c, T(heading), &aether_font_26, C_TEXT);
    wrap_text(c, T(body), &aether_font_20, C_DIM);
    return c;
}

static void forget_ask(void)
{
    lv_obj_t *c = notice(T_FORGET_ASK, T_FORGET_SUB);
    wide_button(c, T(T_FORGET_YES), C_DANGER_BG, C_DANGER, A_FORGET_YES);
    wide_button(c, T(T_CANCEL), C_BTN, C_TEXT, A_CLOSE);
}

static void forget(void)
{
    if (!os_appdata_remove(STATIONS_FILE) || os_map_put(NULL, 0, sizeof(os_map_point_t)) < 0) {
        close_button(notice(T_FORGET_FAIL, T_FORGET_FAIL_SUB));
        return;
    }
    memset(s_store, 0, sizeof *s_store);
    s_unsaved = s_map_old = s_no_card = false;
    s_save_us = 0;
    os_modal_close();
}

/* The groups of the filter, by the tab it is for. */
enum { G_SHOW, G_HOW, G_BAND, G_MODE };

static void filter_paint(void)
{
    const int at[4] = {(int)s_show, s_direct, (int)s_band, (int)s_mode};
    for (int g = 0; g < 4; g++) {
        for (int i = 0; i < SHOW_COUNT; i++) {
            if (s_chip[g][i]) {
                chip_paint(s_chip[g][i], at[g] == i);
            }
        }
    }
}

static void filter_group(lv_obj_t *c, int heading, int g, action_t a, const char *const *names, int count)
{
    group(c, T(heading));
    lv_obj_t *r = chips(c);
    for (int k = 0; k < count; k++) {
        int n = 0;
        for (int i = 0; i < s_store->slots; i++) {
            const aprs_saved_t *s = entry(i);
            if (!s_store->e[i].used) {
                continue;
            }
            switch (g) {
            case G_SHOW: n += passes_show(s, (show_t)k); break;
            case G_HOW: n += !k || !s->via[0]; break;
            case G_BAND: n += s->repeater && passes_band(s, (band_t)k); break;
            default: n += s->repeater && passes_mode(s, (mode_t_)k); break;
            }
        }
        char s[96];
        snprintf(s, sizeof s, "%s · %d", names[k], n);
        s_chip[g][k] = chip(r, s, a, k, false);
    }
}

/* What there is to choose from, each with how many. */
static void filter_open(void)
{
    lv_obj_t *c = sheet_open(T_FILTER);
    memset(s_chip, 0, sizeof s_chip);
    if (stations_tab()) {
        const char *show[] = {T(T_ALL), T(T_F_MOVING), T(T_F_FIXED), T(T_F_DIGIS), T(T_F_WEATHER), T(T_TAB_REPEATERS),
            T(T_F_OBJECTS)};
        const char *how[] = {T(T_ALL), T(T_F_DIRECT)};
        filter_group(c, T_F_KIND, G_SHOW, A_SHOW, show, SHOW_COUNT);
        filter_group(c, T_F_HOW, G_HOW, A_DIRECT, how, 2);
    } else {
        const char *band[] = {T(T_ALL), "2 m", "70 cm", T(T_F_OTHER)};
        const char *mode[] = {T(T_ALL), "FM", T(T_F_DIGITAL)};
        filter_group(c, T_F_BAND, G_BAND, A_BAND, band, BAND_COUNT);
        filter_group(c, T_MODE, G_MODE, A_MODE, mode, MODE_COUNT);
    }
    filter_paint();
    close_button(c);
}

static void sort_open(void)
{
    static const int SORT_T[SORT_COUNT] = {T_BY_RECENT, T_BY_NEAR, T_BY_SIGNAL, T_BY_BEACONS, T_NAME, T_FREQUENCY};
    lv_obj_t *c = sheet_open(T_SORT);
    lv_obj_t *r = chips(c);
    for (int i = 0; i < SORT_COUNT; i++) {
        if (stations_tab() ? i != SORT_FREQ : i != SORT_COUNTS) {
            chip(r, T(SORT_T[i]), A_SORT, i, s_sort[list_of_tab()] == i);
        }
    }
    if (s_here.state != OS_LOCATION_FIX) {
        wrap_text(c, T(s_here.state == OS_LOCATION_OFF ? T_LOCATION_OFF : T_LOCATION_WAIT), &aether_font_20, C_DIM);
    }
}

/* ------------------------------------------------------------------ detail */

/* "Car · 4 min ago" */
static void detail_line(int i, char *out, size_t cap)
{
    const aprs_saved_t *s = entry(i);
    char ago[32];
    char v[96];
    fmt_ago(age_of(i), ago, sizeof ago);
    snprintf(v, sizeof v, s->object ? T(T_ANNOUNCED) : "%s", ago);
    snprintf(out, cap, "%s", s->repeater ? T(T_K_VOICE_REPEATER) : kind_name(s));
    join(out, cap, v);
}

static void detail_head(lv_obj_t *list, int i)
{
    lv_obj_t *r = flex(list, LV_FLEX_FLOW_ROW, 20);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    tile(r, kind_icon(entry(i)), 72, C_ACCENT);
    lv_obj_t *col = flex(r, LV_FLEX_FLOW_COLUMN, 4);
    lv_obj_set_width(col, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(col, 1);
    wrap_text(col, entry(i)->name, &aether_font_32, C_TEXT);
    char line[160];
    detail_line(i, line, sizeof line);
    s_heard_line = wrap_text(col, line, &aether_font_20, C_DIM);
}

static void quote_card(lv_obj_t *list, const char *s)
{
    if (s[0]) {
        char q[APRS_COMMENT_LEN + 16];
        snprintf(q, sizeof q, T(T_QUOTE), s);
        wrap_text(card(list), q, &aether_font_26, C_TEXT);
    }
}

/* A line that goes to the tip and back fills the arrow: LVGL draws no solid
 * shapes for an app. */
static void arrow(lv_obj_t *parent, double degrees)
{
    enum { SIDE = 104, STEPS = 12 };
    lv_obj_t *ring = box(parent, 0, SIDE / 2);
    lv_obj_set_clickable(ring, false);
    lv_obj_set_style_bg_opa(ring, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(ring, 3, LV_PART_MAIN);
    lv_obj_set_style_border_color(ring, lv_color_hex(C_BTN), LV_PART_MAIN);
    lv_obj_set_size(ring, SIDE, SIDE);
    const double c = cos(degrees * RAD);
    const double s = sin(degrees * RAD);
    const double mid = SIDE / 2.0 - 3;
    int n = 0;
    for (int i = 0; i <= STEPS; i++) {
        /* Along the back: from one corner to the notch and to the other. */
        const double t = (double)i / STEPS * 2 - 1;
        const double x = 18 * t;
        const double y = 13 + 9 * (t < 0 ? -t : t);
        s_arrow[n].x = (lv_value_precise_t)(mid + x * c - y * s);
        s_arrow[n++].y = (lv_value_precise_t)(mid + x * s + y * c);
        if (i < STEPS) {
            s_arrow[n].x = (lv_value_precise_t)(mid + 26 * s);
            s_arrow[n++].y = (lv_value_precise_t)(mid - 26 * c);
        }
    }
    lv_obj_t *l = lv_line_create(ring);
    lv_line_set_points(l, s_arrow, (uint32_t)n);
    lv_obj_set_style_line_width(l, 4, LV_PART_MAIN);
    lv_obj_set_style_line_color(l, lv_color_hex(C_ACCENT), LV_PART_MAIN);
    lv_obj_set_pos(l, 0, 0);
}

static void place_card(lv_obj_t *list, const aprs_saved_t *s)
{
    if (!(s->has & APRS_HAS_POS)) {
        return;
    }
    lv_obj_t *c = card(list);
    char where[48];
    char place[64];
    char v[96] = "";
    char n[24];
    where_text(s, where, sizeof where);
    fmt_place(s, place, sizeof place);
    lv_obj_t *r = flex(c, LV_FLEX_FLOW_ROW, 24);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    if (where[0]) {
        arrow(r, bearing(s));
    }
    lv_obj_t *col = flex(r, LV_FLEX_FLOW_COLUMN, 4);
    lv_obj_set_width(col, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(col, 1);
    if (where[0]) {
        wrap_text(col, where, &aether_font_32, C_TEXT);
    }
    wrap_text(col, place, where[0] ? &aether_font_20 : &aether_font_26, where[0] ? C_DIM : C_TEXT);
    if ((s->has & APRS_HAS_MOVE) && s->speed_kmh >= 0.5f) {
        fmt_num(s->speed_kmh, 0, n, sizeof n);
        snprintf(v, sizeof v, "%s km/h", n);
        if (s->course) {
            char head[32];
            snprintf(head, sizeof head, T(T_HEADING), s->course % 360);
            join(v, sizeof v, head);
        }
    }
    if (s->has & APRS_HAS_ALT) {
        fmt_num(s->alt_m, 0, n, sizeof n);
        char alt[40];
        snprintf(alt, sizeof alt, T(T_ALTITUDE), n);
        join(v, sizeof v, alt);
    }
    if (v[0]) {
        wrap_text(col, v, &aether_font_20, C_DIM);
    }
    if (!where[0]) {
        wrap_text(col, T(s_here.state == OS_LOCATION_OFF ? T_LOCATION_OFF : T_LOCATION_WAIT), &aether_font_20, C_DIM);
    }
    wide_button(list, T(T_SEE_ON_MAP), C_ACCENT, C_DARK, A_MAP_ONE);
}

static void weather_card(lv_obj_t *list, const aprs_saved_t *s)
{
    if (!(s->has & APRS_WEATHER_BITS)) {
        return;
    }
    lv_obj_t *c = card(list);
    text(c, T(T_WEATHER), &aether_font_20, C_DIM);
    char n[24];
    char v[96];
    if (s->has & APRS_HAS_TEMP) {
        fmt_num(s->temp_c, 1, n, sizeof n);
        snprintf(v, sizeof v, "%s °C", n);
        pair(c, T(T_TEMPERATURE), v);
    }
    if (s->has & APRS_HAS_HUM) {
        snprintf(v, sizeof v, "%u %%", s->humidity);
        pair(c, T(T_HUMIDITY), v);
    }
    if (s->has & APRS_HAS_PRESS) {
        fmt_num(s->press_hpa, 1, n, sizeof n);
        snprintf(v, sizeof v, "%s hPa", n);
        pair(c, T(T_PRESSURE), v);
    }
    if (s->has & APRS_HAS_WIND) {
        static const int DIR_T[8] = {T_N, T_NE, T_E, T_SE, T_S, T_SW, T_W, T_NW};
        fmt_num(s->wind_kmh, 0, n, sizeof n);
        snprintf(v, sizeof v, "%s km/h %s", n, T(DIR_T[(s->wind_dir % 360 * 2 + 45) / 90 % 8]));
        pair(c, T(T_WIND), v);
    }
    if (s->has & APRS_HAS_GUST) {
        fmt_num(s->gust_kmh, 0, n, sizeof n);
        snprintf(v, sizeof v, "%s km/h", n);
        pair(c, T(T_GUSTS), v);
    }
    if (s->has & APRS_HAS_RAIN1) {
        fmt_num(s->rain1_mm, 1, n, sizeof n);
        snprintf(v, sizeof v, "%s mm", n);
        pair(c, T(T_RAIN_1H), v);
    }
    if (s->has & APRS_HAS_RAIN24) {
        fmt_num(s->rain24_mm, 1, n, sizeof n);
        snprintf(v, sizeof v, "%s mm", n);
        pair(c, T(T_RAIN_24H), v);
    }
}

static void signal_text(const aprs_saved_t *s, char *out, size_t cap)
{
    char n[16];
    fmt_dbm(s->rssi_x2, out, cap);
    fmt_num(s->snr_x4 / 4.0, 1, n, sizeof n);
    char snr[32];
    snprintf(snr, sizeof snr, "SNR %s dB", n);
    join(out, cap, snr);
}

static void hop(lv_obj_t *c, const char *icon, uint32_t colour, const char *name, const char *what)
{
    lv_obj_t *r = flex(c, LV_FLEX_FLOW_ROW, 16);
    lv_obj_set_style_pad_top(r, 8, LV_PART_MAIN);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    tile(r, icon, 48, colour);
    lv_obj_t *col = flex(r, LV_FLEX_FLOW_COLUMN, 2);
    lv_obj_set_width(col, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(col, 1);
    text(col, name, &aether_font_26, C_TEXT);
    wrap_text(col, what, &aether_font_20, C_DIM);
}

/* Who wrote it, whose signal it was and with what strength it came. */
static void way_card(lv_obj_t *list, const aprs_saved_t *s)
{
    lv_obj_t *c = card(list);
    text(c, T(T_WAY), &aether_font_20, C_DIM);
    hop(c, kind_icon(s), C_ACCENT, s->name, T(s->via[0] ? T_AUTHOR : T_AUTHOR_DIRECT));
    if (s->via[0]) {
        hop(c, AETHER_SYM_NODES, C_RELAY, s->via, T(T_HEARD_THIS));
    }
    char v[48];
    signal_text(s, v, sizeof v);
    hop(c, AETHER_SYM_PERSON, C_YOU, T(T_YOU), v);
}

static void author_card(lv_obj_t *list, const aprs_saved_t *s)
{
    lv_obj_t *c = card(list);
    char v[64];
    text(c, T(T_WHO), &aether_font_20, C_DIM);
    pair(c, T(T_K_STATION), s->by);
    pair(c, T(T_THROUGH), s->via[0] ? s->via : T(T_DIRECT));
    signal_text(s, v, sizeof v);
    pair(c, T(T_SIGNAL), v);
}

static void activity_card(lv_obj_t *list, const aprs_entry_t *e)
{
    const aprs_saved_t *s = &e->s;
    lv_obj_t *c = card(list);
    char v[64];
    text(c, T(T_ACTIVITY), &aether_font_20, C_DIM);
    if (s->first) {
        os_time_stamp((long long)s->first, v, sizeof v);
        pair(c, T(T_FIRST), v);
    }
    snprintf(v, sizeof v, "%u", (unsigned)s->count);
    pair(c, T(T_BEACONS_HEARD), v);
    const uint32_t every = aprs_store_interval(e);
    if (every) {
        snprintf(v, sizeof v, T(every < 120 ? T_EVERY_S : T_EVERY_M), (int)(every < 120 ? every : (every + 30) / 60));
        pair(c, T(T_INTERVAL), v);
    }
    if (s->has & APRS_HAS_BATT) {
        char n[16];
        fmt_num(s->batt_mv / 1000.0, 2, n, sizeof n);
        snprintf(v, sizeof v, "%s V", n);
        pair(c, T(T_BATTERY), v);
    }
}

static void tune_cards(lv_obj_t *list, const aprs_saved_t *s)
{
    char v[96];
    char w[24];
    lv_obj_t *c = card(list);
    text(c, T(T_LISTEN_ON), &aether_font_20, C_DIM);
    fmt_mhz(s->freq_hz, v, sizeof v);
    wrap_text(c, v, &aether_font_32, C_TEXT);

    c = card(list);
    text(c, T(T_TO_USE), &aether_font_20, C_DIM);
    if (s->has & APRS_HAS_SHIFT) {
        fmt_mhz((uint32_t)((int32_t)s->freq_hz + s->shift_hz), v, sizeof v);
        if (s->shift_hz) {
            fmt_shift(s->shift_hz, w, sizeof w);
            snprintf(v + strlen(v), sizeof v - strlen(v), " (%s)", w);
        }
    } else {
        snprintf(v, sizeof v, "%s", T(T_NOT_SAID));
    }
    pair(c, T(T_SEND_ON), v);
    pair(c, T(T_MODE), mode_name(s) ? mode_name(s) : T(T_NOT_SAID));
    tone_text(s, v, sizeof v);
    pair(c, T(T_TONE), v);
    if (s->has & APRS_HAS_RANGE) {
        fmt_km(s->range_km, v, sizeof v);
    } else {
        snprintf(v, sizeof v, "%s", T(T_NOT_SAID));
    }
    pair(c, T(T_RANGE), v);
}

static void build_detail(lv_obj_t *page, int i)
{
    const aprs_entry_t *e = &s_store->e[i];
    const aprs_saved_t *s = &e->s;
    lv_obj_t *list = scroller(page);
    detail_head(list, i);
    if (s->repeater) {
        tune_cards(list, s);
    }
    quote_card(list, s->comment);
    quote_card(list, s->status);
    place_card(list, s);
    weather_card(list, s);
    if (s->object) {
        author_card(list, s);
    } else {
        way_card(list, s);
    }
    activity_card(list, e);
    if (s->repeater) {
        wrap_text(list, T(T_REP_UNCHECKED), &aether_font_20, C_DIM);
    }
}

/* ------------------------------------------------------------------ render */

static void render(void)
{
    s_pending = false;
    s_dirty = false;
    s_last_render_us = esp_timer_get_time();
    if (!s_root) {
        return;
    }
    lv_obj_clean(s_root);
    s_heard_line = s_status = s_scroll = s_list = s_more = NULL;
    s_row_count = 0;
    lv_obj_set_scrollable(s_root, false);
    lv_obj_update_layout(s_root);
    s_wide = lv_obj_get_width(s_root) > lv_obj_get_height(s_root);
    if (!s_store) {
        text(s_root, T(T_NO_MEMORY), &aether_font_26, C_TEXT);
        return;
    }

    lv_obj_t *page = box(s_root, 0, 0);
    lv_obj_set_style_bg_opa(page, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_clickable(page, false);
    lv_obj_set_size(page, lv_pct(100), lv_pct(100));
    lv_obj_set_style_pad_hor(page, 32, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(page, s_wide ? 8 : 16, LV_PART_MAIN);
    lv_obj_set_style_pad_row(page, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);

    if (s_detail >= 0 && s_store->e[s_detail].used) {
        build_detail(page, s_detail);
        return;
    }
    s_detail = -1;
    lv_obj_t *tabs = chips(page);
    lv_obj_set_style_pad_top(tabs, 0, LV_PART_MAIN);
    static const int TAB_T[] = {T_TAB_STATIONS, T_TAB_REPEATERS, T_TAB_FRAMES};
    for (int i = 0; i < 3; i++) {
        lv_obj_set_style_pad_hor(chip(tabs, T(TAB_T[i]), A_TAB, i, s_tab == i), 16, LV_PART_MAIN);
    }
    if (s_tab == TAB_FRAMES) {
        s_shown = 0;
    } else {
        order_entries(true);
        if (s_wide) {
            /* Sideways the height is short: on the tabs' row, at its far end. */
            lv_obj_t *gap = flex(tabs, LV_FLEX_FLOW_ROW, 0);
            lv_obj_set_width(gap, 1);
            lv_obj_set_flex_grow(gap, 1);
            list_chips(tabs);
        }
    }
    char st[160];
    status_text(st, sizeof st);
    s_status = wrap_text(page, st, &aether_font_20, C_DIM);
    if (s_no_card) {
        wrap_text(page, T(T_NO_CARD), &aether_font_20, C_WARN);
    }
    if (s_tab == TAB_FRAMES) {
        build_frames(page);
        return;
    }
    if (!s_wide) {
        list_chips(chips(page));
    }
    build_entries(page);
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

/* Each second: the ages, the distances and what came, in place. */
static void refresh_in_place(void)
{
    static int shown_of; /* the entries there were when the screen was drawn */
    if (s_detail >= 0 && s_heard_line) {
        char line[160];
        detail_line(s_detail, line, sizeof line);
        set_text(s_heard_line, line);
    }
    if (s_tab == TAB_FRAMES || s_detail >= 0) {
        return;
    }
    order_entries(false);
    const int n = s_tab == TAB_REPEATERS ? aprs_store_count(s_store, true) : total();
    const bool first = (n > 0) != (shown_of > 0);
    shown_of = n;
    if (first || (n > 0 && (s_shown == 0) != (s_list == NULL))) {
        request_render(); /* the first of all, or to pass the filter; or the last */
        return;
    }
    if (s_status) {
        char s[160];
        status_text(s, sizeof s);
        set_text(s_status, s);
    }
    if (s_list) {
        list_fill();
    }
}

static void here_tick(void)
{
    const os_location_state_t was = s_here.state;
    s_here.size = sizeof s_here;
    os_location_get(&s_here);
    if (s_here.state != was) {
        s_dirty = true; /* distances come, or go */
    }
}

static void tick_cb(lv_timer_t *t)
{
    (void)t;
    radio_tick();
    const int64_t now = esp_timer_get_time();
    if (now - s_last_render_us < 1000000) {
        return;
    }
    here_tick();
    stations_save(false);
    if (s_dirty) {
        request_render();
    } else {
        s_last_render_us = now;
        refresh_in_place();
    }
}

/* ------------------------------------------------------------------ actions */

static void map_open(const char *id)
{
    /* The app closes and Maps opens; what is not kept yet goes with it. */
    if (!map_put() || !os_map_open(id)) {
        close_button(notice(T_MAP_FAIL, T_MAP_FAIL_SUB));
    }
}

static void act_cb(lv_event_t *e)
{
    const uintptr_t c = (uintptr_t)lv_event_get_user_data(e);
    const int v = (int)(c & 0xffff);
    char id[24];
    switch ((action_t)(c >> 16)) {
    case A_TAB: s_tab = v; break;
    case A_ENTRY:
        /* The row can be another's by the time the finger lifts. */
        if (lv_event_get_code(e) == LV_EVENT_PRESSED) {
            s_pressed = s_rows[v].entry;
            return;
        }
        s_detail = s_pressed >= 0 ? s_pressed : s_rows[v].entry;
        s_pressed = -1;
        break;
    case A_SETTINGS: settings_open(); return;
    case A_CHANNEL:
        if (s_channel != v) {
            s_channel = v;
            settings_save();
            channel_paint();
            radio_open();
        }
        break;
    case A_FILTER: filter_open(); return;
    case A_ORDER: sort_open(); return;
    case A_SORT:
        s_sort[list_of_tab()] = (uint8_t)v;
        settings_save();
        os_modal_close();
        break;
    case A_SHOW: s_show = (show_t)v; filter_paint(); break;
    case A_DIRECT: s_direct = v; filter_paint(); break;
    case A_BAND: s_band = (band_t)v; filter_paint(); break;
    case A_MODE: s_mode = (mode_t_)v; filter_paint(); break;
    case A_CLEAR:
        s_show = SHOW_ALL;
        s_direct = false;
        s_band = BAND_ALL;
        s_mode = MODE_ALL;
        break;
    case A_MAP: map_open(NULL); return;
    case A_MAP_ONE:
        if (s_detail >= 0) {
            map_id(entry(s_detail), id, sizeof id);
            map_open(id);
        }
        return;
    case A_FORGET: forget_ask(); return;
    case A_FORGET_YES: forget(); break;
    case A_CLOSE: os_modal_close(); return;
    }
    request_render();
}

/* ---------------------------------------------------------------- lifecycle */

static void on_resize(lv_event_t *e)
{
    (void)e;
    request_render();
}

static void on_create(lv_obj_t *root)
{
    s_root = root;
    s_pending = false;
    s_tab = TAB_STATIONS;
    s_detail = s_pressed = s_return_to = -1;
    s_from_map = false;
    s_heard_head = s_heard_count = 0;
    s_show = SHOW_ALL;
    s_direct = false;
    s_band = BAND_ALL;
    s_mode = MODE_ALL;
    s_shown = 0;
    s_radio = -1;
    s_reopen_us = s_save_us = 0;
    s_unsaved = s_no_card = s_map_old = false;
    memset(&s_here, 0, sizeof s_here);
    s_store = calloc(1, sizeof *s_store);
    s_rows = calloc(ROWS_MAX, sizeof *s_rows);
    s_heard = calloc(FRAMES_MAX, sizeof *s_heard);
    if (!s_store || !s_rows || !s_heard) {
        free(s_store);
        s_store = NULL;
    }
    if (s_store) {
        settings_load();
        stations_load();
        os_location_start();
        here_tick();
        char id[24];
        if (os_map_opened(id, sizeof id)) {
            s_detail = map_find(id);
            s_from_map = s_detail >= 0;
        }
        radio_open();
        s_tick = lv_timer_create(tick_cb, TICK_MS, NULL);
    }
    render();
    lv_obj_add_event_cb(root, on_resize, LV_EVENT_SIZE_CHANGED, NULL);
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
    if (s_sheet) {
        os_modal_close();
    }
    if (s_store) {
        radio_close();
        os_location_stop();
        stations_save(true);
        map_put();
    }
    free(s_store);
    free(s_rows);
    free(s_heard);
    s_store = NULL;
    s_rows = NULL;
    s_heard = NULL;
    s_scroll = s_list = NULL;
    s_root = NULL;
}

static bool on_back(void)
{
    if (!s_store || s_detail < 0) {
        return false;
    }
    if (s_from_map) {
        char id[24];
        s_from_map = false;
        map_id(entry(s_detail), id, sizeof id);
        if (map_put() && os_map_open(id)) {
            return true;
        }
    }
    s_return_to = s_detail;
    s_detail = -1;
    request_render();
    return true;
}

/* Its name, icon and colour are in apps/aprs/manifest.json. */
static const aether_app_t APP = {
    .api = AETHER_API,
    .on_create = on_create,
    .on_destroy = on_destroy,
    .on_back = on_back,
};
AETHER_APP(APP) // NOLINT(bugprone-casting-through-void): the SDK's entry macro; C has no reinterpret_cast
