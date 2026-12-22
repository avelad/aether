/*
 * wM-Bus — the utility meters around you, heard on 868.95 MHz
 * (docs/apps/WMBUS.md). An external app: built from apps/wmbus/ and loaded
 * from the microSD (docs/apps/EXTERNAL-APPS.md).
 *
 * The radio is os_rf.h's FRAME wM-Bus. The keyboard's CC1101 and V1's SX1262
 * hear T1 and C1 at once; the LR2021's modem one of them at a time, so on a
 * board with only the LR2021 the person picks C1, T1 or both in turns. With
 * the CC1101 attached it does the listening, Meshtastic carries on, and the
 * LoRa chip can be added beside it. Sessions are read from an lv_timer with
 * a zero timeout (os_rf_read allows it on the LVGL task); a frame is a few
 * hundred bytes every few seconds, and taking it apart is microseconds.
 *
 * Frames are taken apart by wm_frame.c; keys come from keys.txt in the app's
 * directory on the card. Nothing is sent: the app only listens.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "aether/app.h"
#include "aether_font.h"
#include "esp_timer.h"
#include "lvgl.h"
#include "os_appdata.h"
#include "os_i18n.h"
#include "os_metrics.h"
#include "os_modal.h"
#include "os_rf.h"
#include "os_svc.h"
#include "wm_frame.h"

#include "wmbus_i18n_T.inc"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}

#define C_CARD   0x161b22
#define C_BTN    0x26303b
#define C_TEXT   0xe6edf3
#define C_DIM    0x9da7b3
#define C_ACCENT 0x3fb6e8
#define C_DARK   0x04141c
#define C_GOOD   0x31d35a
#define C_WARN   0xffb020
#define C_BAD    0xff7c8a

#define OWNER        "wmbus"
#define METERS_MAX   200
#define FRAMES_MAX   40
#define KEYS_MAX     32
#define SESSIONS_MAX 2
#define ALT_US       (30 * 1000000LL) /* the LR2021 switches modes this often */
#define TICK_MS      200
#define REORDER_US   (5 * 1000000LL)  /* the list moves no more often than this */

/* ------------------------------------------------------------------ state */

typedef struct {
    uint16_t m;          /* link layer: who sent it */
    uint8_t a[6];
    uint8_t mode;        /* OS_RF_WMBUS_T1 or _C1, the last frame's */
    int16_t rssi_x2;
    uint8_t lqi;
    uint32_t frames;
    uint32_t crc_bad;    /* transmissions no copy of which passed every CRC */
    bool last_bad;       /* the last transmission's, so far */
    bool good;           /* a frame with every block's CRC good has come */
    int64_t first_us, last_us;
    uint16_t len;
    uint8_t raw[WM_FRAME_MAX]; /* the last frame, from C */
    wm_frame_t f;              /* the last frame, taken apart */
} meter_t;

typedef struct {
    int64_t t_us;
    uint8_t mode;
    int16_t rssi_x2;
    uint32_t crc_bad;
    uint16_t len;
    uint8_t raw[WM_FRAME_MAX];
} heard_t;

typedef struct {
    os_rf_session_t *s;
    int index;
    os_rf_info_t info;
    uint8_t mode;         /* what it was opened for */
    int64_t opened_us;
    os_rf_err_t err;      /* the last open's answer */
} sess_t;

enum { TAB_METERS, TAB_FRAMES, TAB_KEYS };
enum { LR_C1, LR_T1, LR_ALT };
typedef enum { SORT_FIRST, SORT_SIGNAL, SORT_RECENT, SORT_KIND, SORT_NUMBER, SORT_COUNT } sort_t;
typedef enum { SHOW_ALL, SHOW_READ, SHOW_LOCKED, SHOW_COUNT } show_t;

/* A row of the list. Rows stay where they are and are filled with whichever
 * meter comes there, so the list grows and is put in order without moving
 * under the finger: the app API can neither move a widget nor read how far
 * a list has scrolled. */
typedef struct {
    lv_obj_t *row, *bar, *title, *sub, *rssi, *state;
    int meter;
    int drawn;      /* the state its last label shows, or -1 */
    uint32_t named; /* a hash of the title it shows */
} row_t;

static meter_t *s_meters; /* METERS_MAX, from the heap */
static int s_meter_count;
static wm_frame_t *s_now; /* the frame being taken apart, from the heap */
static heard_t *s_heard;  /* FRAMES_MAX, a ring, newest at s_heard_head - 1 */
static int s_heard_head, s_heard_count;
static wm_key_t s_keys[KEYS_MAX];
static int s_key_count;

static sess_t s_sess[SESSIONS_MAX];
static int s_sess_count;
static int s_radio_count;  /* os_rf_count() when the plan was made */
static int64_t s_replan_us;

static int s_lr_mode = LR_ALT;
static bool s_also_lora;

/* How the list is looked at. The order is a preference and is kept; a filter
 * is about the meters around now and starts off each time. */
static sort_t s_sort = SORT_FIRST;
static show_t s_show = SHOW_ALL;
static int s_medium = -1;           /* a wm_medium_t, or -1 for every one */
static uint8_t s_order[METERS_MAX]; /* the meters shown, first to last */
static int s_shown;
static int64_t s_ordered_us;

static lv_obj_t *s_root;
static lv_timer_t *s_tick;
static bool s_pending;
static bool s_wide;
static int s_tab = TAB_METERS;
static int s_detail = -1;  /* the meter open, or -1 for the tabs */
static bool s_dirty;       /* the screen's structure changed */
static int64_t s_last_render_us;

/* Labels updated in place each second. */
static lv_obj_t *s_status;
static lv_obj_t *s_list; /* the meters' list, or NULL when it is not on screen */
static row_t *s_rows;    /* METERS_MAX, from the heap */
static int s_row_count;
static int s_pressed = -1; /* the meter under the finger when it came down */
static int s_return_to = -1; /* the meter to come back to from its detail */
static lv_obj_t *s_sheet; /* the filter or the order, while open */
static lv_obj_t *s_medium_chip[WM_MEDIUM_COUNT + 1];
static lv_obj_t *s_show_chip[SHOW_COUNT];

/* -------------------------------------------------------------- settings */

#define SETTINGS_FILE    "settings"
#define SETTINGS_VERSION 1
#define KEYS_FILE        "keys.txt"

static void settings_load(void)
{
    uint8_t b[4];
    const int n = os_appdata_read(SETTINGS_FILE, b, sizeof b);
    if (n >= 3 && b[0] == SETTINGS_VERSION) {
        if (b[1] <= LR_ALT) {
            s_lr_mode = b[1];
        }
        s_also_lora = b[2] != 0;
        s_sort = n > 3 && b[3] < SORT_COUNT ? (sort_t)b[3] : SORT_FIRST;
    }
}

static void settings_save(void)
{
    const uint8_t b[4] = {SETTINGS_VERSION, (uint8_t)s_lr_mode, (uint8_t)s_also_lora, (uint8_t)s_sort};
    os_appdata_write(SETTINGS_FILE, b, sizeof b);
}

static void keys_load(void)
{
    s_key_count = 0;
    char path[160];
    if (os_appdata_path(KEYS_FILE, path, sizeof path) < 0) {
        return;
    }
    FILE *fp = fopen(path, "r");
    if (!fp) {
        return;
    }
    char *text = malloc(8192);
    if (text) {
        const size_t n = fread(text, 1, 8191, fp);
        text[n] = '\0';
        s_key_count = wm_keys_parse(text, s_keys, KEYS_MAX);
        free(text);
    }
    fclose(fp);
}

static const uint8_t *key_for(const uint8_t *a)
{
    for (int i = 0; i < s_key_count; i++) {
        if (memcmp(s_keys[i].id, a, 4) == 0) {
            return s_keys[i].key;
        }
    }
    return NULL;
}

/* The frame taken apart with the key for its meter, if there is one. */
static void take_apart(const uint8_t *raw, size_t len, wm_frame_t *f)
{
    wm_frame_parse(raw, len, NULL, f);
    uint16_t m;
    const uint8_t *a;
    wm_meter_address(f, &m, &a);
    const uint8_t *key = key_for(a);
    if (!key) {
        key = key_for(f->a);
    }
    if (key && f->sec != WM_PLAIN) {
        wm_frame_parse(raw, len, key, f);
    }
}

/* -------------------------------------------------------------- formatting */

/* v with `dec` decimals, trailing zeros dropped, the language's decimal mark. */
static void fmt_num(double v, int dec, char *out, size_t cap)
{
    dec = dec > 6 ? 6 : dec;
    int64_t scale = 1;
    for (int i = 0; i < dec; i++) {
        scale *= 10;
    }
    const bool neg = v < 0;
    const int64_t x = (int64_t)((neg ? -v : v) * (double)scale + 0.5);
    const int64_t whole = x / scale;
    int64_t frac = x % scale;
    int fd = dec;
    while (fd > 0 && frac % 10 == 0) {
        frac /= 10;
        fd--;
    }
    if (fd == 0) {
        snprintf(out, cap, "%s%lld", neg ? "-" : "", (long long)whole);
    } else {
        snprintf(out, cap, "%s%lld%c%0*lld", neg ? "-" : "", (long long)whole,
            os_i18n_lang() == OS_LANG_EN ? '.' : ',', fd, (long long)frac);
    }
}

static void fmt_ago(int64_t us, char *out, size_t cap)
{
    const int64_t s = (esp_timer_get_time() - us) / 1000000;
    if (s < 60) {
        snprintf(out, cap, T(T_AGO_S), (int)s);
    } else if (s < 3600) {
        snprintf(out, cap, T(T_AGO_M), (int)(s / 60));
    } else {
        snprintf(out, cap, T(T_AGO_H), (int)(s / 3600));
    }
}

static void fmt_rssi(int16_t x2, char *out, size_t cap)
{
    char n[16];
    fmt_num(x2 / 2.0, 1, n, sizeof n);
    snprintf(out, cap, "%s dBm", n);
}

static const char *mode_name(uint8_t mode)
{
    return mode == OS_RF_WMBUS_T1 ? "T1" : "C1";
}

static const int MEDIUM_T[WM_MEDIUM_COUNT] = {
    T_M_OTHER, T_M_ELECTRICITY, T_M_GAS, T_M_HEAT, T_M_WARM_WATER, T_M_WATER,
    T_M_HCA, T_M_COOLING, T_M_SMOKE, T_M_CONVERTER, T_M_REPEATER, T_M_SENSOR,
};

static const uint32_t MEDIUM_C[WM_MEDIUM_COUNT] = {
    0x7d8896, 0xf5c542, 0xff8a65, 0xff6b4a, 0xff9f43, 0x3fb6e8,
    0xd4537e, 0x6cc3ff, 0xbbbbbb, 0x9a8cff, 0x9a8cff, 0x31d35a,
};

static const struct {
    char code[4];
    const char *name;
} MFCT[] = {
    {"APA", "Apator"},      {"BMT", "BMETERS"},  {"DME", "Diehl"},     {"EFE", "Engelmann"},
    {"ELS", "Elster"},      {"HYD", "Hydrometer"}, {"ITW", "Itron"},   {"KAM", "Kamstrup"},
    {"LUG", "Landis+Gyr"},  {"QDS", "Qundis"},   {"SEN", "Sensus"},    {"SON", "Sontex"},
    {"TCH", "Techem"},      {"ZRI", "Zenner"},   {"ZRM", "Zenner"},    {"IST", "ista"},
    {"BHG", "Brunata"},     {"MAD", "Maddalena"}, {"WEH", "Wehrle"},   {"AMT", "Aquametro"},
    {"APT", "Apator"},      {"BMP", "BMETERS"},  {"BFW", "BFW"},       {"GWF", "GWF"},
    {"LSE", "Landis & Staefa"}, {"SAP", "Sappel"}, {"SPL", "Sappel"},
};

static const char *mfct_name(uint16_t m, char code[4])
{
    wm_mfct(m, code);
    for (size_t i = 0; i < sizeof MFCT / sizeof *MFCT; i++) {
        if (strcmp(MFCT[i].code, code) == 0) {
            return MFCT[i].name;
        }
    }
    return code;
}

/* What the meter is: its own address when a converter carries it. */
static wm_medium_t meter_medium(const meter_t *mt)
{
    return wm_frame_medium(&mt->f);
}

typedef enum { ST_READABLE, ST_ENCRYPTED, ST_KEY_OK, ST_BAD_KEY, ST_UNKNOWN, ST_DAMAGED } state_t;

static state_t meter_state(const meter_t *mt)
{
    const wm_frame_t *f = &mt->f;
    if (!mt->good) {
        return ST_DAMAGED;
    }
    switch (f->sec) {
    case WM_ENCRYPTED:
    case WM_UNSUPPORTED: return ST_ENCRYPTED;
    case WM_BAD_KEY: return ST_BAD_KEY;
    case WM_DECRYPTED: return ST_KEY_OK;
    case WM_PLAIN:
    default: return (f->tch.model != WM_TCH_NONE || f->layout != WM_L_NONE || f->records || f->status[0]) ? ST_READABLE : ST_UNKNOWN;
    }
}

static const int STATE_T[] = {T_ST_READABLE, T_ST_ENCRYPTED, T_ST_KEY_OK, T_ST_BAD_KEY, T_ST_UNKNOWN, T_ST_DAMAGED};
static const uint32_t STATE_C[] = {C_GOOD, C_WARN, C_GOOD, C_BAD, C_DIM, C_WARN};

/* ------------------------------------------------------------------ radio */

static void sess_close(sess_t *x)
{
    if (x->s) {
        os_rf_close(x->s);
        os_chip_release((os_chip_t)x->info.os_chip, OWNER);
        x->s = NULL;
    }
}

static void sess_open(sess_t *x, uint8_t mode)
{
    os_rf_cfg_t cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.size = sizeof cfg;
    cfg.mode = OS_RF_FRAME;
    cfg.proto = OS_RF_PROTO_WMBUS;
    cfg.proto_mode = mode;
    x->mode = mode;
    x->err = os_rf_open(x->index, &cfg, &x->s);
    if (x->err == OS_RF_OK) {
        os_chip_claim((os_chip_t)x->info.os_chip, OWNER, false);
        x->opened_us = esp_timer_get_time();
    } else {
        x->s = NULL;
    }
}

static uint8_t mode_for(const os_rf_info_t *info)
{
    if (info->wmbus_modes & (1u << OS_RF_WMBUS_T1C1)) {
        return OS_RF_WMBUS_T1C1;
    }
    return s_lr_mode == LR_T1 ? OS_RF_WMBUS_T1 : OS_RF_WMBUS_C1;
}

static void radios_stop(void)
{
    for (int i = 0; i < s_sess_count; i++) {
        sess_close(&s_sess[i]);
    }
    s_sess_count = 0;
}

/* The CC1101 listens when it is here; the LoRa chip on its own when it is
 * not, or beside it when the person asks. */
static void radios_plan(void)
{
    radios_stop();
    s_radio_count = os_rf_count();
    int cc = -1;
    int lora = -1;
    os_rf_info_t info;
    for (int i = 0; i < s_radio_count; i++) {
        memset(&info, 0, sizeof info);
        info.size = sizeof info;
        if (!os_rf_info(i, &info) || !(info.protocols & (1u << OS_RF_PROTO_WMBUS))) {
            continue;
        }
        if (info.chip == OS_RF_CHIP_CC1101) {
            cc = i;
        } else if (lora < 0) {
            lora = i;
        }
    }
    const int pick[SESSIONS_MAX] = {cc >= 0 ? cc : lora, cc >= 0 && s_also_lora ? lora : -1};
    for (int k = 0; k < SESSIONS_MAX; k++) {
        if (pick[k] < 0) {
            continue;
        }
        sess_t *x = &s_sess[s_sess_count++];
        memset(x, 0, sizeof *x);
        x->index = pick[k];
        x->info.size = sizeof x->info;
        os_rf_info(pick[k], &x->info);
        sess_open(x, mode_for(&x->info));
    }
}

/* The LoRa chip, if the board has one, for the options. */
static bool lora_info(os_rf_info_t *out)
{
    const int n = os_rf_count();
    for (int i = 0; i < n; i++) {
        memset(out, 0, sizeof *out);
        out->size = sizeof *out;
        if (os_rf_info(i, out) && out->chip != OS_RF_CHIP_CC1101) {
            return true;
        }
    }
    return false;
}

static bool have_cc1101(void)
{
    os_rf_info_t info;
    const int n = os_rf_count();
    for (int i = 0; i < n; i++) {
        memset(&info, 0, sizeof info);
        info.size = sizeof info;
        if (os_rf_info(i, &info) && info.chip == OS_RF_CHIP_CC1101) {
            return true;
        }
    }
    return false;
}

static meter_t *meter_find(const uint8_t *raw, size_t len, bool *created)
{
    *created = false;
    const uint16_t m = (uint16_t)(raw[1] | (raw[2] << 8));
    for (int i = 0; i < s_meter_count; i++) {
        if (s_meters[i].m == m && memcmp(s_meters[i].a, raw + 3, 6) == 0) {
            return &s_meters[i];
        }
    }
    if (s_meter_count >= METERS_MAX || len < 10) {
        return NULL;
    }
    meter_t *mt = &s_meters[s_meter_count++];
    memset(mt, 0, sizeof *mt);
    mt->m = m;
    memcpy(mt->a, raw + 3, 6);
    *created = true;
    return mt;
}

static void heard(const os_rf_rec_t *rec, const uint8_t *raw, size_t len)
{
    if (len < 10) {
        return;
    }
    if (len > WM_FRAME_MAX) {
        len = WM_FRAME_MAX;
    }
    heard_t *h = &s_heard[s_heard_head];
    s_heard_head = (s_heard_head + 1) % FRAMES_MAX;
    if (s_heard_count < FRAMES_MAX) {
        s_heard_count++;
    }
    h->t_us = rec->t_us;
    h->mode = rec->proto_mode;
    h->rssi_x2 = rec->rssi_x2;
    h->crc_bad = rec->crc_bad;
    h->len = (uint16_t)len;
    memcpy(h->raw, raw, len);

    /* Its first block carries who sent it: failed, the address is noise
     * and would list a meter that does not exist. */
    if (rec->crc_bad & 1u) {
        s_dirty = s_dirty || s_tab == TAB_FRAMES;
        return;
    }
    bool created;
    meter_t *mt = meter_find(raw, len, &created);
    if (!mt) {
        return;
    }
    /* Two radios hear one transmission a few ms apart, and a meter sends
     * every few seconds at the most: within a second it is the same frame,
     * counted once, its strongest copy's signal, its clean copy's bytes. */
    const int64_t since = rec->t_us - mt->last_us;
    const bool again = mt->frames > 0 && since < 1000000 && since > -1000000;
    if (again) {
        if (rec->rssi_x2 > mt->rssi_x2) {
            mt->rssi_x2 = rec->rssi_x2;
            mt->lqi = rec->lqi;
        }
        if (rec->crc_bad || !mt->last_bad) {
            s_dirty = s_dirty || s_tab == TAB_FRAMES;
            return;
        }
        mt->crc_bad--;
        mt->last_bad = false;
    } else {
        mt->frames++;
        mt->last_bad = rec->crc_bad != 0;
        if (mt->last_bad) {
            mt->crc_bad++;
        }
        if (!mt->first_us) {
            mt->first_us = rec->t_us;
        }
        mt->last_us = rec->t_us;
        mt->rssi_x2 = rec->rssi_x2;
        mt->lqi = rec->lqi;
    }
    mt->mode = rec->proto_mode;
    /* A frame with a bad block keeps the meter's last good reading; until
     * one comes, the meter is what its first block says, and no reading. */
    if (!rec->crc_bad) {
        mt->good = true;
    }
    if (!rec->crc_bad || !mt->good) {
        take_apart(raw, len, s_now);
        /* So does a compact one whose format has not come yet. */
        if (!s_now->compact_unread || !(mt->f.records || mt->f.status[0])) {
            mt->len = (uint16_t)len;
            memcpy(mt->raw, raw, len);
            mt->f = *s_now;
        }
    }
    if (!mt->good) {
        memset(&mt->f, 0, sizeof mt->f);
        mt->f.c = raw[0];
        mt->f.m = mt->m;
        memcpy(mt->f.a, mt->a, sizeof mt->a);
    }
    s_dirty = s_dirty || (created && s_meter_count == 1) || s_tab == TAB_FRAMES || s_detail == (int)(mt - s_meters);
}

static void radio_tick(void)
{
    static uint8_t buf[WM_FRAME_MAX + 16];
    const int64_t now = esp_timer_get_time();
    bool stopped = false;
    for (int i = 0; i < s_sess_count; i++) {
        sess_t *x = &s_sess[i];
        for (int n = 0; x->s && n < 32; n++) {
            os_rf_rec_t rec;
            memset(&rec, 0, sizeof rec);
            rec.size = sizeof rec;
            if (!os_rf_read(x->s, &rec, buf, sizeof buf, 0)) {
                break;
            }
            if (rec.type == OS_RF_REC_FRAME) {
                heard(&rec, buf, rec.bytes < sizeof buf ? rec.bytes : sizeof buf);
            } else if (rec.type == OS_RF_REC_STOPPED) {
                sess_close(x);
                x->err = (os_rf_err_t)rec.status;
                stopped = true;
            }
        }
        /* The LR2021's modem takes one mode: in turns, both. */
        if (x->s && s_lr_mode == LR_ALT && !(x->info.wmbus_modes & (1u << OS_RF_WMBUS_T1C1)) &&
            now - x->opened_us > ALT_US) {
            const uint8_t next = x->mode == OS_RF_WMBUS_C1 ? OS_RF_WMBUS_T1 : OS_RF_WMBUS_C1;
            sess_close(x);
            sess_open(x, next);
            s_dirty = true;
        }
    }
    if (stopped && !s_replan_us) {
        s_replan_us = now + 2000000;
    }
    if (os_rf_count() != s_radio_count && !s_replan_us) {
        s_replan_us = now + 1000000; /* the keyboard came or went */
    }
    if (s_replan_us && now > s_replan_us) {
        s_replan_us = 0;
        radios_plan();
        s_dirty = true;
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
    A_TAB, A_METER, A_LRMODE, A_ALSO, A_RELOAD, A_FILTER, A_ORDER, A_MEDIUM, A_SHOW, A_SORT, A_CLEAR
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

/* A reading: its value is short and its name can be long, so the name takes
 * the room left and wraps. */
static void reading(lv_obj_t *parent, const char *k, const char *v)
{
    lv_obj_t *r = flex(parent, LV_FLEX_FLOW_ROW, 16);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *name = text(r, k, &aether_font_20, C_DIM);
    lv_obj_set_flex_grow(name, 1);
    lv_label_set_long_mode(name, LV_LABEL_LONG_WRAP);
    text(r, v, &aether_font_26, C_TEXT);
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

/* -------------------------------------------------------- filter and order */

static bool filtering(void)
{
    return s_medium >= 0 || s_show != SHOW_ALL;
}

static bool passes_show(const meter_t *mt, show_t show)
{
    const state_t st = meter_state(mt);
    switch (show) {
    case SHOW_READ: return st == ST_READABLE || st == ST_KEY_OK;
    case SHOW_LOCKED: return st == ST_ENCRYPTED || st == ST_BAD_KEY;
    default: return true;
    }
}

static bool passes(const meter_t *mt)
{
    return (s_medium < 0 || (int)meter_medium(mt) == s_medium) && passes_show(mt, s_show);
}

/* The number as it is printed: its bytes come last first. */
static int cmp_number(const uint8_t *a, const uint8_t *b)
{
    for (int i = 3; i >= 0; i--) {
        if (a[i] != b[i]) {
            return a[i] < b[i] ? -1 : 1;
        }
    }
    return 0;
}

static int cmp_meters(const void *pa, const void *pb)
{
    const int ia = *(const uint8_t *)pa;
    const int ib = *(const uint8_t *)pb;
    const meter_t *x = &s_meters[ia];
    const meter_t *y = &s_meters[ib];
    int c = 0;
    if (s_sort == SORT_SIGNAL) {
        c = y->rssi_x2 - x->rssi_x2;
    } else if (s_sort == SORT_RECENT) {
        c = (y->last_us > x->last_us) - (y->last_us < x->last_us);
    } else if (s_sort == SORT_KIND || s_sort == SORT_NUMBER) {
        uint16_t mx;
        uint16_t my;
        const uint8_t *ax;
        const uint8_t *ay;
        wm_meter_address(&x->f, &mx, &ax);
        wm_meter_address(&y->f, &my, &ay);
        if (s_sort == SORT_KIND) {
            c = (int)meter_medium(x) - (int)meter_medium(y);
            c = c ? c : (int)mx - (int)my;
            c = c ? c : memcmp(ax + 4, ay + 4, 2); /* version and type: the model */
        }
        c = c ? c : cmp_number(ax, ay);
    }
    return c ? c : ia - ib; /* then as they were first heard */
}

/* Which meters are shown and where. In the order they were first heard a new
 * one only adds a row; any other order would move under the finger with every
 * frame, so it is worked out again every few seconds, or at once when asked. */
static void order_meters(bool now)
{
    const int64_t t = esp_timer_get_time();
    if (!now && s_sort != SORT_FIRST && t - s_ordered_us < REORDER_US) {
        return;
    }
    s_ordered_us = t;
    s_shown = 0;
    for (int i = 0; i < s_meter_count; i++) {
        if (passes(&s_meters[i])) {
            s_order[s_shown++] = (uint8_t)i;
        }
    }
    if (s_sort != SORT_FIRST) {
        qsort(s_order, (size_t)s_shown, sizeof s_order[0], cmp_meters);
    }
}

/* --------------------------------------------------------------- the texts */

static void meter_title(const meter_t *mt, char *out, size_t cap)
{
    uint16_t m;
    const uint8_t *a;
    wm_meter_address(&mt->f, &m, &a);
    char code[4];
    const char *maker = mfct_name(m, code);
    const char *model = wm_model(m, a[4], a[5]);
    if (model) {
        snprintf(out, cap, "%s · %s %s", T(MEDIUM_T[meter_medium(mt)]), maker, model);
    } else {
        snprintf(out, cap, "%s · %s", T(MEDIUM_T[meter_medium(mt)]), maker);
    }
}

/* "85695823 via TCH 10636364" or just the id. */
static void meter_ids(const meter_t *mt, char *out, size_t cap)
{
    uint16_t m;
    const uint8_t *a;
    wm_meter_address(&mt->f, &m, &a);
    char id[9];
    wm_id_text(a, id);
    if (mt->f.tpl_long && (m != mt->m || memcmp(a, mt->a, 4) != 0)) {
        char code[4];
        char link[9];
        wm_mfct(mt->m, code);
        wm_id_text(mt->a, link);
        snprintf(out, cap, T(T_VIA), id, code, link);
    } else {
        snprintf(out, cap, "%s", id);
    }
}

static void status_text(char *out, size_t cap)
{
    char radios[96] = "";
    size_t o = 0;
    bool any = false;
    for (int i = 0; i < s_sess_count; i++) {
        const sess_t *x = &s_sess[i];
        if (!x->s) {
            continue;
        }
        const char *what = x->mode == OS_RF_WMBUS_T1C1 ? "T1+C1" : mode_name(x->mode);
        o += (size_t)snprintf(radios + o, sizeof radios - o, "%s%s %s", any ? " · " : "", x->info.name, what);
        any = true;
        if (o >= sizeof radios) {
            break;
        }
    }
    if (!any) {
        snprintf(out, cap, "%s", T(T_NO_RADIO));
        return;
    }
    if (filtering()) {
        snprintf(out, cap, T(T_STATUS_SHOWN), radios, s_shown, s_meter_count);
    } else if (s_meter_count == 1) {
        snprintf(out, cap, T(T_STATUS_ONE), radios);
    } else {
        snprintf(out, cap, T(T_STATUS), radios, s_meter_count);
    }
}

static void row_sub_text(const meter_t *mt, char *out, size_t cap)
{
    char ids[48];
    char ago[24];
    meter_ids(mt, ids, sizeof ids);
    fmt_ago(mt->last_us, ago, sizeof ago);
    snprintf(out, cap, "%s · %s · %s", ids, mode_name(mt->mode), ago);
}

/* ----------------------------------------------------------------- screens */

static void set_text(lv_obj_t *l, const char *s)
{
    if (strcmp(lv_label_get_text(l), s) != 0) {
        lv_label_set_text(l, s);
    }
}

static void row_create(row_t *r, int slot)
{
    lv_obj_t *row = lv_button_create(s_list);
    lv_obj_set_style_bg_color(row, lv_color_hex(C_CARD), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(row, 16, LV_PART_MAIN);
    lv_obj_set_width(row, lv_pct(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(row, OS_ROW_MIN, LV_PART_MAIN);
    lv_obj_set_style_pad_left(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_right(row, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(row, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_column(row, 20, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_add_event_cb(row, act_cb, LV_EVENT_PRESSED, ACT(A_METER, slot));
    lv_obj_add_event_cb(row, act_cb, LV_EVENT_CLICKED, ACT(A_METER, slot));

    r->bar = box(row, 0, 4);
    lv_obj_set_clickable(r->bar, false);
    lv_obj_set_size(r->bar, 8, 64);

    lv_obj_t *mid = flex(row, LV_FLEX_FLOW_COLUMN, 4);
    lv_obj_set_width(mid, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(mid, 1);
    r->title = text(mid, "", &aether_font_26, C_TEXT);
    lv_obj_set_width(r->title, lv_pct(100));
    lv_label_set_long_mode(r->title, LV_LABEL_LONG_DOT);
    r->sub = text(mid, "", &aether_font_20, C_DIM);
    lv_obj_set_width(r->sub, lv_pct(100));
    lv_label_set_long_mode(r->sub, LV_LABEL_LONG_WRAP);

    lv_obj_t *right = flex(row, LV_FLEX_FLOW_COLUMN, 4);
    lv_obj_set_width(right, LV_SIZE_CONTENT);
    lv_obj_set_flex_align(right, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    r->rssi = text(right, "", &aether_font_26, C_TEXT);
    r->state = text(right, "", &aether_font_20, C_DIM);
    r->row = row;
    r->meter = -1;
    r->drawn = -1;
    r->named = 0;
}

static void row_fill(row_t *r, int meter)
{
    const meter_t *mt = &s_meters[meter];
    char s[96];
    r->meter = meter;
    /* By its hash: a label cut with dots does not give its text back. */
    meter_title(mt, s, sizeof s);
    uint32_t h = 2166136261u; /* FNV-1a */
    for (const char *p = s; *p; p++) {
        h = (h ^ (uint8_t)*p) * 16777619u;
    }
    if (h != r->named) {
        r->named = h;
        lv_label_set_text(r->title, s);
        lv_obj_set_style_bg_color(r->bar, lv_color_hex(MEDIUM_C[meter_medium(mt)]), LV_PART_MAIN);
    }
    row_sub_text(mt, s, sizeof s);
    set_text(r->sub, s);
    fmt_num(mt->rssi_x2 / 2.0, 0, s, sizeof s);
    snprintf(s + strlen(s), sizeof s - strlen(s), " dBm");
    set_text(r->rssi, s);
    const state_t st = meter_state(mt);
    if ((int)st != r->drawn) {
        r->drawn = (int)st;
        lv_label_set_text(r->state, T(STATE_T[st]));
        lv_obj_set_style_text_color(r->state, lv_color_hex(STATE_C[st]), LV_PART_MAIN);
    }
}

/* The rows brought up to date, one for each meter shown. */
static void list_fill(void)
{
    while (s_row_count > s_shown) {
        lv_obj_delete(s_rows[--s_row_count].row);
    }
    for (int i = 0; i < s_shown; i++) {
        if (i == s_row_count) {
            row_create(&s_rows[s_row_count++], i);
        }
        row_fill(&s_rows[i], s_order[i]);
    }
}

static int kind_name(void)
{
    static const int SHOW_T[SHOW_COUNT] = {T_FILTER, T_F_READ, T_F_LOCKED};
    return s_medium >= 0 ? MEDIUM_T[s_medium] : SHOW_T[s_show];
}

/* The filter and the order in force, each on the chip that changes it. */
static void list_chips(lv_obj_t *r)
{
    static const int SHORT_T[SORT_COUNT] = {T_SORT, T_S_SIGNAL, T_S_RECENT, T_S_KIND, T_S_NUMBER};
    char s[96];
    if (s_medium >= 0 && s_show != SHOW_ALL) {
        snprintf(s, sizeof s, "%s +1", T(kind_name()));
    } else {
        snprintf(s, sizeof s, "%s", T(kind_name()));
    }
    lv_obj_set_style_pad_hor(chip(r, s, A_FILTER, 0, filtering()), 16, LV_PART_MAIN);
    if (s_sort == SORT_FIRST) {
        snprintf(s, sizeof s, "%s", T(T_SORT));
    } else {
        snprintf(s, sizeof s, T(T_SORTED), T(SHORT_T[s_sort]));
    }
    lv_obj_set_style_pad_hor(chip(r, s, A_ORDER, 0, s_sort != SORT_FIRST), 16, LV_PART_MAIN);
}

static void build_meters(lv_obj_t *page)
{
    lv_obj_t *list = scroller(page);
    if (s_meter_count == 0) {
        lv_obj_t *c = card(list);
        text(c, T(T_LISTENING), &aether_font_26, C_TEXT);
        wrap_text(c, T(T_LISTENING_SUB), &aether_font_20, C_DIM);
        return;
    }
    if (s_shown == 0) {
        lv_obj_t *c = card(list);
        wrap_text(c, T(T_F_NONE), &aether_font_26, C_TEXT);
        chip(chips(c), T(T_F_CLEAR), A_CLEAR, 0, false);
        return;
    }
    s_list = list;
    list_fill();
    for (int i = 0; i < s_shown && s_return_to >= 0; i++) {
        if (s_order[i] == s_return_to) {
            lv_obj_update_layout(list);
            lv_obj_scroll_to_view(s_rows[i].row, LV_ANIM_OFF);
        }
    }
    s_return_to = -1;
}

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

static void filter_paint(void)
{
    for (int i = 0; i <= WM_MEDIUM_COUNT; i++) {
        if (s_medium_chip[i]) {
            chip_paint(s_medium_chip[i], s_medium == i - 1);
        }
    }
    for (int i = 0; i < SHOW_COUNT; i++) {
        chip_paint(s_show_chip[i], (int)s_show == i);
    }
}

/* What there is to choose from: the kinds heard so far, each with how many. */
static void filter_open(void)
{
    int count[WM_MEDIUM_COUNT] = {0};
    int by_show[SHOW_COUNT] = {0};
    for (int i = 0; i < s_meter_count; i++) {
        count[meter_medium(&s_meters[i])]++;
        for (int k = 0; k < SHOW_COUNT; k++) {
            by_show[k] += passes_show(&s_meters[i], (show_t)k);
        }
    }
    lv_obj_t *c = sheet_open(T_FILTER);
    char s[96];
    group(c, T(T_F_KIND));
    lv_obj_t *r = chips(c);
    snprintf(s, sizeof s, "%s · %d", T(T_F_ALL), s_meter_count);
    s_medium_chip[0] = chip(r, s, A_MEDIUM, 0, s_medium < 0);
    for (int i = 0; i < WM_MEDIUM_COUNT; i++) {
        s_medium_chip[i + 1] = NULL;
        if (count[i] || s_medium == i) {
            snprintf(s, sizeof s, "%s · %d", T(MEDIUM_T[i]), count[i]);
            s_medium_chip[i + 1] = chip(r, s, A_MEDIUM, i + 1, s_medium == i);
        }
    }
    group(c, T(T_F_STATE));
    r = chips(c);
    static const int SHOW_T[SHOW_COUNT] = {T_F_ALL, T_F_READ, T_F_LOCKED};
    for (int i = 0; i < SHOW_COUNT; i++) {
        snprintf(s, sizeof s, "%s · %d", T(SHOW_T[i]), by_show[i]);
        s_show_chip[i] = chip(r, s, A_SHOW, i, (int)s_show == i);
    }
}

static void sort_open(void)
{
    static const int SORT_T[SORT_COUNT] = {T_BY_FIRST, T_BY_SIGNAL, T_BY_RECENT, T_BY_KIND, T_BY_NUMBER};
    lv_obj_t *r = chips(sheet_open(T_SORT));
    for (int i = 0; i < SORT_COUNT; i++) {
        chip(r, T(SORT_T[i]), A_SORT, i, (int)s_sort == i);
    }
}

static void hex_text(const uint8_t *b, size_t n, size_t max, char *out, size_t cap)
{
    size_t o = 0;
    for (size_t i = 0; i < n && i < max && o + 4 < cap; i++) {
        o += (size_t)snprintf(out + o, cap - o, i ? " %02X" : "%02X", b[i]);
    }
    if (n > max && o + 4 < cap) {
        snprintf(out + o, cap - o, " …");
    }
}

static void build_frames(lv_obj_t *page)
{
    lv_obj_t *list = scroller(page);
    if (s_heard_count == 0) {
        lv_obj_t *c = card(list);
        text(c, T(T_LISTENING), &aether_font_26, C_TEXT);
        wrap_text(c, T(T_FRAMES_SUB), &aether_font_20, C_DIM);
        return;
    }
    for (int k = 0; k < s_heard_count; k++) {
        const heard_t *h = &s_heard[(s_heard_head - 1 - k + FRAMES_MAX) % FRAMES_MAX];
        lv_obj_t *c = card(list);
        lv_obj_set_style_pad_all(c, 16, LV_PART_MAIN);
        char code[4];
        char id[9];
        char rssi[24];
        char ago[24];
        char line[128];
        wm_mfct((uint16_t)(h->raw[1] | (h->raw[2] << 8)), code);
        wm_id_text(h->raw + 3, id);
        fmt_rssi(h->rssi_x2, rssi, sizeof rssi);
        snprintf(line, sizeof line, "%s · %s %s · %u B · %s", mode_name(h->mode), code, id, h->len, rssi);
        text(c, line, &aether_font_26, C_TEXT);
        fmt_ago(h->t_us, ago, sizeof ago);
        if (h->crc_bad) {
            snprintf(line, sizeof line, "%s · %s", ago, T(T_CRC_BAD_BLOCKS));
        } else {
            snprintf(line, sizeof line, "%s · %s", ago, T(T_CRC_OK));
        }
        text(c, line, &aether_font_20, h->crc_bad ? C_WARN : C_DIM);
        char hx[160];
        hex_text(h->raw, h->len, 40, hx, sizeof hx);
        wrap_text(c, hx, &aether_font_20, C_DIM);
    }
}

static void lr_options(lv_obj_t *c, const os_rf_info_t *lora, bool alone)
{
    char s[96];
    if (alone) {
        snprintf(s, sizeof s, T(T_LR_LISTENS), lora->name);
        text(c, s, &aether_font_26, C_TEXT);
        wrap_text(c, T(T_PAUSES_MESH), &aether_font_20, C_DIM);
    }
    snprintf(s, sizeof s, T(T_LR_ONE_MODE), lora->name);
    wrap_text(c, s, &aether_font_20, C_DIM);
    lv_obj_t *r = chips(c);
    chip(r, "C1", A_LRMODE, LR_C1, s_lr_mode == LR_C1);
    chip(r, "T1", A_LRMODE, LR_T1, s_lr_mode == LR_T1);
    chip(r, T(T_ALTERNATE), A_LRMODE, LR_ALT, s_lr_mode == LR_ALT);
}

static void build_keys(lv_obj_t *page)
{
    lv_obj_t *list = scroller(page);
    os_rf_info_t lora;
    const bool has_lora = lora_info(&lora);
    const bool cc = have_cc1101();
    const bool lr = has_lora && !(lora.wmbus_modes & (1u << OS_RF_WMBUS_T1C1));

    group(list, T(T_LISTEN));
    lv_obj_t *c = card(list);
    if (cc) {
        text(c, T(T_CC_LISTENS), &aether_font_26, C_TEXT);
        wrap_text(c, T(T_CC_LISTENS_SUB), &aether_font_20, C_DIM);
        if (has_lora) {
            lv_obj_t *r = flex(c, LV_FLEX_FLOW_ROW, 16);
            lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
            lv_obj_set_style_pad_top(r, 16, LV_PART_MAIN);
            lv_obj_t *col = flex(r, LV_FLEX_FLOW_COLUMN, 4);
            lv_obj_set_width(col, LV_SIZE_CONTENT);
            lv_obj_set_flex_grow(col, 1);
            char s[96];
            snprintf(s, sizeof s, T(T_ALSO_LORA), lora.name);
            wrap_text(col, s, &aether_font_26, C_TEXT);
            wrap_text(col, T(T_ALSO_LORA_SUB), &aether_font_20, C_DIM);
            lv_obj_t *sw = lv_switch_create(r);
            lv_obj_set_size(sw, 96, 52);
            lv_obj_set_ext_click_area(sw, 24);
            if (s_also_lora) {
                lv_obj_add_state(sw, LV_STATE_CHECKED);
            }
            lv_obj_add_event_cb(sw, act_cb, LV_EVENT_VALUE_CHANGED, ACT(A_ALSO, 0));
            if (s_also_lora && lr) {
                lr_options(c, &lora, false);
            }
        }
    } else if (lr) {
        lr_options(c, &lora, true);
    } else if (has_lora) {
        char s[96];
        snprintf(s, sizeof s, T(T_SX_LISTENS), lora.name);
        text(c, s, &aether_font_26, C_TEXT);
        wrap_text(c, T(T_PAUSES_MESH), &aether_font_20, C_DIM);
    }

    group(list, T(T_KEYS_GROUP));
    lv_obj_t *k = card(list);
    if (s_key_count == 0) {
        text(k, T(T_NO_KEYS), &aether_font_26, C_TEXT);
    }
    for (int i = 0; i < s_key_count; i++) {
        char id[9];
        uint8_t a[6] = {0};
        memcpy(a, s_keys[i].id, 4);
        wm_id_text(a, id);
        pair(k, id, s_keys[i].label[0] ? s_keys[i].label : T(T_KEY_AES));
    }
    wrap_text(k, T(T_KEYS_HOW), &aether_font_20, C_DIM);
    lv_obj_t *r = chips(k);
    chip(r, T(T_RELOAD), A_RELOAD, 0, false);
}

static bool is_date(const wm_record_t *r)
{
    return r->q == WM_Q_DATE || r->q == WM_Q_DATETIME;
}

/* Each quantity's name, and how its value prints: value / div with dec
 * decimals and a unit. The times' tag names them. */
static const struct {
    int name;
    double div;
    uint8_t dec;
    const char *unit;
} QUANTITY[WM_Q_COUNT] = {
    [WM_Q_NONE] = {T_Q_VALUE, 1, 3, ""},
    [WM_Q_ENERGY] = {T_Q_ENERGY, 1000, 3, " kWh"},
    [WM_Q_VOLUME] = {T_Q_VOLUME, 1, 3, " m³"},
    [WM_Q_MASS] = {T_Q_MASS, 1, 3, " kg"},
    [WM_Q_POWER] = {T_Q_POWER, 1000, 3, " kW"},
    [WM_Q_FLOW] = {T_Q_FLOW, 1, 3, " m³/h"},
    [WM_Q_FLOW_TEMP] = {T_Q_FLOW_TEMP, 1, 2, " °C"},
    [WM_Q_RETURN_TEMP] = {T_Q_RETURN_TEMP, 1, 2, " °C"},
    [WM_Q_TEMP_DIFF] = {T_Q_TEMP_DIFF, 1, 2, " K"},
    [WM_Q_EXT_TEMP] = {T_Q_EXT_TEMP, 1, 2, " °C"},
    [WM_Q_PRESSURE] = {T_Q_PRESSURE, 1, 3, " bar"},
    [WM_Q_HCA] = {T_Q_HCA, 1, 3, ""},
    [WM_Q_DATE] = {T_Q_DATE, 1, 0, ""},
    [WM_Q_DATETIME] = {T_Q_DATETIME, 1, 0, ""},
    [WM_Q_VOLTAGE] = {T_Q_VOLTAGE, 1, 2, " V"},
    [WM_Q_YEARS] = {T_Q_DURATION, 1, 1, ""},
    [WM_Q_DAYS] = {T_Q_DURATION, 1, 0, ""},
    [WM_Q_SECONDS] = {T_Q_DURATION, 1, 0, " s"},
    [WM_Q_HOURS] = {T_Q_DURATION, 1, 1, " h"},
    [WM_Q_CURRENT] = {T_Q_CURRENT, 1, 3, " A"},
    [WM_Q_FREQUENCY] = {T_Q_FREQUENCY, 1, 2, " Hz"},
    [WM_Q_HUMIDITY] = {T_Q_HUMIDITY, 1, 1, " %"},
    [WM_Q_REACTIVE_ENERGY] = {T_Q_REACTIVE_ENERGY, 1000, 3, " kvarh"},
    [WM_Q_APPARENT_ENERGY] = {T_Q_APPARENT_ENERGY, 1000, 3, " kVAh"},
    [WM_Q_REACTIVE_POWER] = {T_Q_REACTIVE_POWER, 1000, 3, " kvar"},
    [WM_Q_APPARENT_POWER] = {T_Q_APPARENT_POWER, 1000, 3, " kVA"},
    [WM_Q_FACTOR] = {T_Q_FACTOR, 1, 3, ""},
    [WM_Q_COUNTER] = {T_Q_COUNTER, 1, 0, ""},
};

static void date_text(uint32_t d, char *out, size_t cap)
{
    snprintf(out, cap, "%04u-%02u-%02u", (unsigned)(d / 10000), (unsigned)(d / 100 % 100), (unsigned)(d % 100));
}

static void record_value(const wm_record_t *r, char *out, size_t cap)
{
    char n[32];
    if (is_date(r)) {
        date_text((uint32_t)r->value, n, sizeof n);
        if (r->q == WM_Q_DATE) {
            snprintf(out, cap, "%s", n);
        } else {
            snprintf(out, cap, "%s %02u:%02u", n, (unsigned)(r->minutes / 60), (unsigned)(r->minutes % 60));
        }
        return;
    }
    fmt_num(r->value / QUANTITY[r->q].div, QUANTITY[r->q].dec, n, sizeof n);
    if (r->q == WM_Q_YEARS) {
        snprintf(out, cap, T(T_YEARS), n);
    } else if (r->q == WM_Q_DAYS) {
        snprintf(out, cap, T(T_DAYS), n);
    } else {
        snprintf(out, cap, "%s%s", n, QUANTITY[r->q].unit);
    }
}

/* A flow temperature is a heating circuit's; on a gas or water meter the
 * same VIF is the medium's own temperature, and a heat cost allocator's two
 * are its radiator's and its room's. */
static int quantity_text(const wm_record_t *r, wm_medium_t medium)
{
    if (medium == WM_MEDIUM_HCA) {
        if (r->q == WM_Q_FLOW_TEMP) {
            return T_RADIATOR;
        }
        if (r->q == WM_Q_EXT_TEMP) {
            return T_ROOM;
        }
    }
    const bool heating = medium == WM_MEDIUM_HEAT || medium == WM_MEDIUM_WARM_WATER || medium == WM_MEDIUM_COOLING;
    return r->q == WM_Q_FLOW_TEMP && !heating ? T_Q_TEMP : QUANTITY[r->q].name;
}

/* What a tag says: a name of its own for the value (true), or what to add
 * after the quantity's (false). */
static bool tag_text(const wm_record_t *r, char *out, size_t cap)
{
    switch (r->tag) {
    case WM_TAG_LEAK: snprintf(out, cap, "%s", T(T_TAG_LEAK)); return true;
    case WM_TAG_TAMPER: snprintf(out, cap, "%s", T(T_TAG_TAMPER)); return true;
    case WM_TAG_SEASON: snprintf(out, cap, "%s", T(T_TAG_SEASON)); return true;
    case WM_TAG_BATTERY: snprintf(out, cap, "%s", T(T_TAG_BATTERY)); return true;
    case WM_TAG_TX_PERIOD: snprintf(out, cap, "%s", T(T_TAG_TX_PERIOD)); return true;
    case WM_TAG_OPERATING: snprintf(out, cap, "%s", T(T_TAG_OPERATING)); return true;
    case WM_TAG_TOTAL: snprintf(out, cap, "%s", T(T_TOTAL)); return true;
    case WM_TAG_TARGET:
        if (is_date(r)) {
            snprintf(out, cap, "%s", T(T_PERIOD_END));
            return true;
        }
        snprintf(out, cap, "%s", T(T_LAST_PERIOD));
        return false;
    case WM_TAG_MONTHS_AGO:
        if (r->n > 1) {
            snprintf(out, cap, T(T_TAG_MONTHS_AGO), (unsigned)r->n);
        } else {
            snprintf(out, cap, "%s", T(r->n ? T_TAG_MONTH_AGO : T_TAG_MONTH_NOW));
        }
        return false;
    case WM_TAG_YEARS_AGO: snprintf(out, cap, T(T_TAG_YEARS_AGO), (unsigned)r->n); return false;
    case WM_TAG_MONTH: snprintf(out, cap, T(T_TAG_MONTH), (unsigned)r->n); return false;
    case WM_TAG_BACKFLOW: snprintf(out, cap, "%s", T(T_TAG_BACKFLOW)); return false;
    case WM_TAG_ON: snprintf(out, cap, "%s", T(T_TAG_ON)); return true;
    case WM_TAG_ALARM: snprintf(out, cap, "%s", T(is_date(r) ? T_TAG_LAST_ALARM : T_TAG_ALARMS)); return true;
    case WM_TAG_REMOVED: snprintf(out, cap, "%s", T(is_date(r) ? T_TAG_LAST_REMOVAL : T_TAG_REMOVALS)); return true;
    case WM_TAG_TEST: snprintf(out, cap, "%s", T(is_date(r) ? T_TAG_LAST_TEST : T_TAG_TESTS)); return true;
    case WM_TAG_PERIOD: snprintf(out, cap, "%s", T(T_TAG_PERIOD)); return false;
    case WM_TAG_INPUT: snprintf(out, cap, T(T_TAG_INPUT), (unsigned)r->n); return false;
    default: out[0] = '\0'; return false;
    }
}

/* Adds " · word" to a label. */
static void add_word(char *out, size_t cap, const char *word)
{
    const size_t o = strlen(out);
    snprintf(out + o, cap - o, "%s%s", o ? " · " : "", word);
}

/* What the record's own codes say of it, after its name. */
static void add_mods(const wm_record_t *r, char *out, size_t cap)
{
    static const char *const PHASE[] = {"", "L1", "L2", "L3", "N", "L1-L2", "L2-L3", "L3-L1"};
    const bool water = r->q == WM_Q_VOLUME || r->q == WM_Q_FLOW || r->q == WM_Q_MASS;
    const struct {
        uint8_t mod;
        int word;
    } words[] = {
        {WM_MOD_REVERSE, water ? T_TAG_BACKFLOW : T_MOD_EXPORTED},
        {WM_MOD_NET, T_MOD_NET},
        {WM_MOD_COOLING, T_MOD_COOLING},
        {WM_MOD_AVERAGE, T_MOD_AVERAGE},
        {WM_MOD_RESETTABLE, T_MOD_RESETTABLE},
        {WM_MOD_PARTIAL, T_MOD_PARTIAL},
        {WM_MOD_BASE, T_MOD_BASE},
    };
    for (size_t i = 0; i < sizeof words / sizeof words[0]; i++) {
        if (r->mods & words[i].mod) {
            add_word(out, cap, T(words[i].word));
        }
    }
    if (r->phase && r->phase < sizeof PHASE / sizeof PHASE[0]) {
        add_word(out, cap, PHASE[r->phase]);
    }
    char s[48];
    if (r->tariff) {
        snprintf(s, sizeof s, T(T_TARIFF), (unsigned)r->tariff);
        add_word(out, cap, s);
    }
    if (r->subunit) {
        snprintf(s, sizeof s, T(T_SUBUNIT), (unsigned)r->subunit);
        add_word(out, cap, s);
    }
}

/* The date an earlier value is of: the frame's one date with its storage
 * number. */
static const wm_record_t *stored_date(const wm_frame_t *f, uint32_t storage)
{
    const wm_record_t *found = NULL;
    for (int i = 0; storage && i < f->records; i++) {
        const wm_record_t *r = &f->rec[i];
        if (is_date(r) && r->storage == storage && r->tag == WM_TAG_NONE && r->function == 0) {
            if (found) {
                return NULL;
            }
            found = r;
        }
    }
    return found;
}

/* Whether a date is told already, on the values it is of. */
static bool date_told(const wm_frame_t *f, const wm_record_t *d)
{
    if (stored_date(f, d->storage) != d) {
        return false;
    }
    for (int i = 0; i < f->records; i++) {
        const wm_record_t *r = &f->rec[i];
        if (!is_date(r) && r->storage == d->storage && (r->tag == WM_TAG_NONE || r->tag == WM_TAG_PERIOD)) {
            return true;
        }
    }
    return false;
}

static void record_label(const wm_frame_t *f, const wm_record_t *r, wm_medium_t medium, char *out, size_t cap)
{
    char tag[64];
    const bool named = tag_text(r, tag, sizeof tag);
    const bool max = r->function == 1 || (r->mods & WM_MOD_MAX);
    const char *extreme = "";
    if (max) {
        extreme = T(T_MAX);
    } else if (r->function == 2) {
        extreme = T(T_MIN);
    }
    snprintf(out, cap, "%s%s", named ? tag : T(quantity_text(r, medium)), extreme);
    add_mods(r, out, cap);
    if (!named && tag[0]) {
        add_word(out, cap, tag);
    }
    if (r->storage && (r->tag == WM_TAG_NONE || r->tag == WM_TAG_PERIOD)) {
        const wm_record_t *d = is_date(r) ? NULL : stored_date(f, r->storage);
        if (d) {
            date_text((uint32_t)d->value, tag, sizeof tag);
        } else {
            snprintf(tag, sizeof tag, T(T_STORED), (unsigned)r->storage);
        }
        add_word(out, cap, tag);
    }
}

/* The meter's own flags: none, or the names wmbusmeters gives them. */
static void flags_line(lv_obj_t *c, const char *status)
{
    if (strcmp(status, "OK") == 0) {
        pair(c, T(T_FLAGS), T(T_FLAGS_OK));
        return;
    }
    text(c, T(T_FLAGS), &aether_font_20, C_DIM);
    char s[WM_STATUS_MAX];
    size_t i = 0;
    for (; status[i] && i + 1 < sizeof s; i++) {
        s[i] = status[i] == ' ' ? '\n' : status[i]; /* one flag a line */
    }
    s[i] = '\0';
    wrap_text(c, s, &aether_font_20, C_WARN);
}

/* A Techem layout's readings: this period large, then what else it sends. */
static void techem_card(lv_obj_t *c, const wm_tch_t *t)
{
    const bool heat = t->model == WM_TCH_COMPACT5 || t->model == WM_TCH_VARIO451;
    const bool hca = t->model == WM_TCH_FHKV3;
    const char *unit = hca ? T(T_UNITS) : "m³";
    if (heat) {
        unit = "kWh";
    }
    const int dec = heat || hca ? 0 : 1;
    char s[64];
    char n[32];
    if (t->model == WM_TCH_TSD2) {
        if (t->status == 0x00) {
            text(c, T(T_SMOKE_OK), &aether_font_32, C_GOOD);
        } else if (t->status == 0x01) {
            text(c, T(T_SMOKE_ALARM), &aether_font_32, C_BAD);
        } else if (t->status == 0x80) {
            text(c, T(T_SMOKE_DEFECT), &aether_font_32, C_WARN);
        } else {
            snprintf(s, sizeof s, T(T_SMOKE_STATUS), (unsigned)t->status);
            text(c, s, &aether_font_32, C_WARN);
        }
    } else {
        const double big = t->has_periods ? t->current : t->total;
        text(c, T(t->has_periods ? T_THIS_PERIOD : T_TOTAL), &aether_font_20, C_DIM);
        lv_obj_t *r = flex(c, LV_FLEX_FLOW_ROW, 12);
        lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
        fmt_num(big, dec, n, sizeof n);
        text(r, n, &aether_display_48, C_TEXT);
        text(r, unit, &aether_font_26, C_DIM);
    }
    if (t->has_periods) {
        fmt_num(t->previous, dec, n, sizeof n);
        snprintf(s, sizeof s, "%s %s", n, unit);
        pair(c, T(T_LAST_PERIOD), s);
        if (t->has_total) {
            fmt_num(t->total, dec, n, sizeof n);
            snprintf(s, sizeof s, "%s %s", n, unit);
            pair(c, T(T_TOTAL), s);
        }
    }
    const uint32_t dates[2] = {t->prev_date, t->curr_date};
    const int labels[2] = {T_PERIOD_END, T_VALUE_DATE};
    for (int i = 0; i < 2; i++) {
        if (dates[i]) {
            snprintf(s, sizeof s, "%04u-%02u-%02u", (unsigned)(dates[i] / 10000), (unsigned)(dates[i] / 100 % 100),
                (unsigned)(dates[i] % 100));
            pair(c, T(labels[i]), s);
        }
    }
    if (t->has_temps) {
        fmt_num(t->t_room, 2, n, sizeof n);
        snprintf(s, sizeof s, "%s °C", n);
        pair(c, T(T_ROOM), s);
        fmt_num(t->t_radiator, 2, n, sizeof n);
        snprintf(s, sizeof s, "%s °C", n);
        pair(c, T(T_RADIATOR), s);
    }
}

/* What the meter says, or why it cannot be read. */
static void detail_reading(lv_obj_t *c, const meter_t *mt)
{
    const wm_frame_t *f = &mt->f;
    const state_t st = meter_state(mt);
    const wm_medium_t medium = meter_medium(mt);
    if (st == ST_DAMAGED) {
        text(c, T(T_DAMAGED), &aether_font_26, C_WARN);
        wrap_text(c, T(T_DAMAGED_SUB), &aether_font_20, C_DIM);
    } else if (f->tch.model != WM_TCH_NONE) {
        techem_card(c, &f->tch);
    } else if ((f->records > 0 || f->layout != WM_L_NONE || f->status[0]) && (st == ST_READABLE || st == ST_KEY_OK)) {
        for (int i = 0; i < f->records; i++) {
            if (is_date(&f->rec[i]) && date_told(f, &f->rec[i])) {
                continue;
            }
            char k[160];
            char v[48];
            record_label(f, &f->rec[i], medium, k, sizeof k);
            record_value(&f->rec[i], v, sizeof v);
            reading(c, k, v);
        }
        if (f->status[0]) {
            flags_line(c, f->status);
        }
    } else if (st == ST_ENCRYPTED) {
        if (f->sec == WM_UNSUPPORTED || (f->sec_mode != 5 && f->sec_mode != 7)) {
            text(c, T(T_ENCRYPTED_OTHER), &aether_font_26, C_WARN);
        } else {
            char s[160];
            snprintf(s, sizeof s, T(T_ENCRYPTED_MODE), (int)f->sec_mode);
            text(c, s, &aether_font_26, C_WARN);
        }
        wrap_text(c, T(T_ENCRYPTED_SUB), &aether_font_20, C_DIM);
    } else if (st == ST_BAD_KEY) {
        text(c, T(T_BAD_KEY), &aether_font_26, C_BAD);
        wrap_text(c, T(T_BAD_KEY_SUB), &aether_font_20, C_DIM);
    } else if (f->compact_unread) {
        text(c, T(T_COMPACT), &aether_font_26, C_TEXT);
        wrap_text(c, T(T_COMPACT_SUB), &aether_font_20, C_DIM);
    } else {
        /* Plain or opened, and in a layout of the manufacturer's own. */
        text(c, T(T_UNKNOWN), &aether_font_26, C_TEXT);
        wrap_text(c, T(T_UNKNOWN_SUB), &aether_font_20, C_DIM);
    }
}

/* The layers around the readings, by their control information. */
static void layers_text(const wm_frame_t *f, char *s, size_t cap)
{
    size_t o = 0;
    s[0] = '\0';
    if (f->ell) {
        o += (size_t)snprintf(s + o, cap - o, "ELL (%02X)", f->ell_ci);
    }
    if (f->afl && o < cap) {
        o += (size_t)snprintf(s + o, cap - o, "%sAFL%s (90)", o ? " · " : "", f->afl_mac_len ? " + MAC" : "");
    }
    if (f->tpl_ci && o < cap) {
        snprintf(s + o, cap - o, "%sTPL (%02X)", o ? " · " : "", f->tpl_ci);
    }
}

static void build_detail(lv_obj_t *page, const meter_t *mt)
{
    lv_obj_t *list = scroller(page);
    const wm_frame_t *f = &mt->f;
    uint16_t m;
    const uint8_t *a;
    wm_meter_address(f, &m, &a);
    char s[160];
    char id[9];
    char code[4];

    meter_title(mt, s, sizeof s);
    wrap_text(list, s, &aether_font_32, C_TEXT);
    wm_id_text(a, id);
    wm_mfct(m, code);
    snprintf(s, sizeof s, T(T_DETAIL_SUB), code, id, (unsigned)a[4], (unsigned)a[5], mode_name(mt->mode));
    wrap_text(list, s, &aether_font_20, C_DIM);
    if (f->tpl_long && (m != mt->m || memcmp(a, mt->a, 4) != 0)) {
        char link[9];
        wm_mfct(mt->m, code);
        wm_id_text(mt->a, link);
        snprintf(s, sizeof s, T(T_VIA_CONVERTER), code, link);
        wrap_text(list, s, &aether_font_20, C_DIM);
    }

    detail_reading(card(list), mt);

    lv_obj_t *d = card(list);
    if (f->afl_has_mcr) {
        const uint32_t mcr = (uint32_t)f->afl_mcr[0] | ((uint32_t)f->afl_mcr[1] << 8) |
                             ((uint32_t)f->afl_mcr[2] << 16) | ((uint32_t)f->afl_mcr[3] << 24);
        snprintf(s, sizeof s, "%lu", (unsigned long)mcr);
        pair(d, T(T_MESSAGE_NO), s);
    }
    char rssi[24];
    fmt_rssi(mt->rssi_x2, rssi, sizeof rssi);
    if (mt->lqi) {
        snprintf(s, sizeof s, "%s · LQI %u", rssi, mt->lqi);
    } else {
        snprintf(s, sizeof s, "%s", rssi); /* the radio gives none */
    }
    pair(d, T(T_SIGNAL), s);
    if (mt->crc_bad) {
        snprintf(s, sizeof s, T(T_FRAMES_BAD), (unsigned long)mt->frames, (unsigned long)mt->crc_bad);
    } else {
        snprintf(s, sizeof s, "%lu", (unsigned long)mt->frames);
    }
    pair(d, T(T_FRAMES), s);
    if (mt->frames > 1) {
        const int64_t every = (mt->last_us - mt->first_us) / (int64_t)(mt->frames - 1) / 1000000;
        if (every < 120) {
            snprintf(s, sizeof s, T(T_EVERY_S), (int)every);
        } else {
            snprintf(s, sizeof s, T(T_EVERY_M), (int)((every + 30) / 60));
        }
        pair(d, T(T_INTERVAL), s);
    }
    fmt_ago(mt->last_us, s, sizeof s);
    pair(d, T(T_LAST), s);

    layers_text(f, s, sizeof s);
    if (s[0]) {
        pair(d, T(T_LAYERS), s);
    }

    group(list, T(T_LAST_FRAME));
    lv_obj_t *h = card(list);
    char hx[WM_FRAME_MAX * 3 + 8];
    hex_text(mt->raw, mt->len, WM_FRAME_MAX, hx, sizeof hx);
    wrap_text(h, hx, &aether_font_20, C_DIM);
}

static void render(void)
{
    s_pending = false;
    s_dirty = false;
    s_last_render_us = esp_timer_get_time();
    if (!s_root) {
        return;
    }
    lv_obj_clean(s_root);
    s_status = NULL;
    s_list = NULL;
    s_row_count = 0;
    lv_obj_set_scrollable(s_root, false);
    lv_obj_update_layout(s_root);
    const int w = lv_obj_get_width(s_root);
    const int h = lv_obj_get_height(s_root);
    s_wide = w > h;

    lv_obj_t *page = box(s_root, 0, 0);
    lv_obj_set_style_bg_opa(page, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_clickable(page, false);
    lv_obj_set_size(page, lv_pct(100), lv_pct(100));
    lv_obj_set_style_pad_hor(page, 32, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(page, s_wide ? 8 : 16, LV_PART_MAIN);
    lv_obj_set_style_pad_row(page, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);

    if (s_detail >= 0 && s_detail < s_meter_count) {
        build_detail(page, &s_meters[s_detail]);
        return;
    }
    s_detail = -1;
    order_meters(true);
    lv_obj_t *tabs = chips(page);
    lv_obj_set_style_pad_top(tabs, 0, LV_PART_MAIN);
    /* Tighter than an option chip, so the three fit one row on the TFT's
     * narrower portrait in every language. */
    const int tab_v[] = {TAB_METERS, TAB_FRAMES, TAB_KEYS};
    const int tab_t[] = {T_TAB_METERS, T_TAB_FRAMES, T_TAB_KEYS};
    for (int i = 0; i < 3; i++) {
        lv_obj_t *t = chip(tabs, T(tab_t[i]), A_TAB, tab_v[i], s_tab == tab_v[i]);
        lv_obj_set_style_pad_hor(t, 16, LV_PART_MAIN);
    }
    const bool looking = s_tab == TAB_METERS && s_meter_count > 0;
    if (looking && s_wide) {
        /* Sideways the height is short: on the tabs' row, at its far end. */
        lv_obj_t *gap = flex(tabs, LV_FLEX_FLOW_ROW, 0);
        lv_obj_set_width(gap, 1);
        lv_obj_set_flex_grow(gap, 1);
        list_chips(tabs);
    }
    char st[160];
    status_text(st, sizeof st);
    s_status = wrap_text(page, st, &aether_font_20, C_DIM);
    if (looking && !s_wide) {
        list_chips(chips(page));
    }
    switch (s_tab) {
    case TAB_FRAMES: build_frames(page); break;
    case TAB_KEYS: build_keys(page); break;
    default: build_meters(page); break;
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

/* Each second: the count, the ages, the signals and the meters that came,
 * in place. */
static void refresh_in_place(void)
{
    if (s_tab == TAB_METERS && s_detail < 0) {
        order_meters(false);
        if (s_meter_count > 0 && (s_shown == 0) != (s_list == NULL)) {
            request_render(); /* the first to pass the filter, or the last to */
            return;
        }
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

static void tick_cb(lv_timer_t *t)
{
    (void)t;
    radio_tick();
    const int64_t now = esp_timer_get_time();
    if (now - s_last_render_us < 1000000) {
        return;
    }
    if (s_dirty) {
        request_render();
    } else {
        s_last_render_us = now;
        refresh_in_place();
    }
}

/* ------------------------------------------------------------------ actions */

static void act_cb(lv_event_t *e)
{
    const uintptr_t c = (uintptr_t)lv_event_get_user_data(e);
    const int a = (int)(c >> 16);
    const int v = (int)(c & 0xffff);
    switch ((action_t)a) {
    case A_TAB:
        s_tab = v;
        break;
    case A_METER:
        /* The row can be another meter's by the time the finger lifts. */
        if (lv_event_get_code(e) == LV_EVENT_PRESSED) {
            s_pressed = s_rows[v].meter;
            return;
        }
        s_detail = s_pressed >= 0 ? s_pressed : s_rows[v].meter;
        s_pressed = -1;
        break;
    case A_FILTER:
        filter_open();
        return;
    case A_ORDER:
        sort_open();
        return;
    case A_MEDIUM:
        s_medium = v - 1;
        filter_paint();
        break;
    case A_SHOW:
        s_show = (show_t)v;
        filter_paint();
        break;
    case A_CLEAR:
        s_medium = -1;
        s_show = SHOW_ALL;
        break;
    case A_SORT:
        s_sort = (sort_t)v;
        settings_save();
        os_modal_close();
        break;
    case A_LRMODE:
        s_lr_mode = v;
        settings_save();
        radios_plan();
        break;
    case A_ALSO:
        s_also_lora = lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED);
        settings_save();
        radios_plan();
        break;
    case A_RELOAD:
        keys_load();
        for (int i = 0; i < s_meter_count; i++) {
            if (s_meters[i].good) {
                take_apart(s_meters[i].raw, s_meters[i].len, &s_meters[i].f);
            }
        }
        break;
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
    s_tab = TAB_METERS;
    s_detail = -1;
    s_meter_count = 0;
    s_heard_head = s_heard_count = 0;
    s_medium = -1;
    s_show = SHOW_ALL;
    s_sort = SORT_FIRST;
    s_shown = 0;
    s_pressed = s_return_to = -1;
    s_meters = calloc(METERS_MAX, sizeof *s_meters);
    s_rows = calloc(METERS_MAX, sizeof *s_rows);
    s_heard = calloc(FRAMES_MAX, sizeof *s_heard);
    s_now = calloc(1, sizeof *s_now);
    settings_load();
    keys_load();
    if (s_meters && s_rows && s_heard && s_now) {
        radios_plan();
    }
    render();
    lv_obj_add_event_cb(root, on_resize, LV_EVENT_SIZE_CHANGED, NULL);
    s_tick = lv_timer_create(tick_cb, TICK_MS, NULL);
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
    radios_stop();
    free(s_meters);
    free(s_rows);
    free(s_heard);
    free(s_now);
    s_meters = NULL;
    s_rows = NULL;
    s_list = NULL;
    s_heard = NULL;
    s_now = NULL;
    s_root = NULL;
}

static bool on_back(void)
{
    if (s_detail < 0) {
        return false;
    }
    s_return_to = s_detail;
    s_detail = -1;
    request_render();
    return true;
}

/* Its name, icon and colour are in apps/wmbus/manifest.json. */
static const aether_app_t APP = {
    .api = AETHER_API,
    .on_create = on_create,
    .on_destroy = on_destroy,
    .on_back = on_back,
};
AETHER_APP(APP) // NOLINT(bugprone-casting-through-void): the SDK's entry macro; C has no reinterpret_cast
