/*
 * LoRaWAN — the devices and networks around you on Europe's 868 MHz
 * (docs/apps/LORAWAN.md). An external app: built from apps/lorawan/ and loaded
 * from the microSD (docs/apps/EXTERNAL-APPS.md).
 *
 * The radio is os_rf.h's LORA mode. The networks answer on 869.525 MHz, strong
 * and from high up; the devices send on three channels, weak and from
 * anywhere, with the opposite polarity: one radio hears one of the two at a
 * time, so the person picks which, or both in turns. The LR2021 hears four
 * spreading factors at once and the SX1262 one, which it takes turns at.
 *
 * lw_frame.c takes the frames apart. Nothing is decrypted, sent or kept: the
 * devices heard are forgotten when the app closes.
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
#include "os_time.h"
#include "lw_frame.h"
#include "lw_turn.h"

#include "lorawan_i18n_T.inc"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}

#define C_CARD   0x161b22
#define C_BTN    0x26303b
#define C_TEXT   0xe6edf3
#define C_DIM    0x9da7b3
#define C_ACCENT 0x2dd4bf
#define C_DARK   0x04201c
#define C_DOWN   C_ACCENT /* from the network */
#define C_UP     0x8ab4ff /* from a device */
#define C_WARN   0xffb020

#define OWNER       "lorawan"
#define DEVS_MAX    200
#define FRAMES_MAX  40
#define BARS_MAX    12
#define NETS_MAX    24
#define TURN_US     (30 * 1000000LL)
#define TICK_MS     200
#define REORDER_US  (5 * 1000000LL) /* the list moves no more often than this */

#define BW_HZ     125000u
#define SYNC_WORD 0x34

/* ------------------------------------------------------------------ state */

enum { DOWN, UP, SIDES };

/* What has come one way: the network's replies, or the device's sendings. */
typedef struct {
    uint32_t frames;
    int64_t last_us;
    lw_frame_t f;          /* the last */
    uint16_t from_fcnt;    /* where the interval is counted from */
    int64_t from_us;
    uint32_t every_s;      /* 0: not known */
    uint8_t cmd_count;     /* the commands of the last frame that had any */
    bool cmds_rest;
    lw_cmd_t cmd[LW_CMDS_MAX];
} side_t;

typedef struct {
    bool join;             /* known by its DevEUI, asking to join */
    bool doubtful;         /* nothing but unsound frames so far */
    uint32_t addr;
    uint8_t dev_eui[8], join_eui[8];
    bool has_join_eui;
    uint32_t frames;
    int64_t last_us;
    uint8_t last_side;
    uint8_t sf;
    int16_t rssi_x2;
    int8_t snr_x4;
    int16_t bar[BARS_MAX]; /* the last signals, half-dBm, the newest last */
    uint8_t bar_side[BARS_MAX];
    uint8_t bars;
    side_t side[SIDES];
} device_t;

typedef struct {
    int64_t t_us;
    uint8_t side;
    uint8_t sf;
    uint8_t crc;           /* os_rf_rec_t.lora_crc */
    int16_t rssi_x2;
    uint8_t len;
    uint8_t raw[LW_FRAME_MAX];
} heard_t;

enum { TAB_DEVICES, TAB_FRAMES };
typedef enum { SORT_RECENT, SORT_SIGNAL, SORT_FRAMES, SORT_ADDRESS, SORT_FIRST, SORT_COUNT } sort_t;
typedef enum { SHOW_ALL, SHOW_DOWN, SHOW_UP, SHOW_JOIN, SHOW_DOUBT, SHOW_COUNT } show_t;

/* A row of the list. Rows stay where they are and are filled with whichever
 * device comes there, so the list grows and is put in order without moving
 * under the finger. */
typedef struct {
    lv_obj_t *row, *bar, *title, *sub, *rssi, *state;
    int dev;
    int drawn;      /* the state its last label shows, or -1 */
} row_t;

static device_t *s_devs;   /* DEVS_MAX, from the heap */
static int s_dev_count;
static heard_t *s_heard; /* FRAMES_MAX, a ring, newest at s_heard_head - 1 */
static int s_heard_head, s_heard_count;

static os_rf_session_t *s_sess;
static os_rf_info_t s_info;
static int s_radio;        /* its index, or -1 */
static int s_radio_count;  /* os_rf_count() when the plan was made */
static lw_turn_t s_turn;
static unsigned s_turns;   /* taken since the plan was made */
static int64_t s_turn_us;  /* when this one started */
static int64_t s_replan_us;

static lw_hear_t s_hear = LW_HEAR_DOWN;

/* How the list is looked at. The order is a preference and is kept; a filter
 * is about the devices around now and starts off each time. */
static sort_t s_sort = SORT_RECENT;
static show_t s_show = SHOW_ALL;
static const char *s_net;           /* a network's name, or NULL for all */
static const char *s_net_pick[NETS_MAX];
static int s_net_picks;
static uint8_t s_order[DEVS_MAX];   /* the devices shown, first to last */
static int s_shown;
static int64_t s_ordered_us;

static lv_obj_t *s_root;
static lv_timer_t *s_tick;
static bool s_pending;
static bool s_wide;
static int s_tab = TAB_DEVICES;
static int s_detail = -1;  /* the device open, or -1 for the tabs */
static bool s_dirty;       /* the screen's structure changed */
static int64_t s_last_render_us;

static lv_obj_t *s_status;
static lv_obj_t *s_list;   /* the devices' list, or NULL when it is not on screen */
static row_t *s_rows;      /* DEVS_MAX, from the heap */
static int s_row_count;
static int s_pressed = -1; /* the device under the finger when it came down */
static int s_return_to = -1; /* the device to come back to from its detail */
static lv_obj_t *s_sheet;  /* what to listen to, the filter or the order */
static lv_obj_t *s_net_chip[NETS_MAX + 1];
static lv_obj_t *s_show_chip[SHOW_COUNT];
static lv_obj_t *s_hear_dot[LW_HEAR_COUNT];

/* -------------------------------------------------------------- settings */

#define SETTINGS_FILE    "settings"
#define SETTINGS_VERSION 1

static void settings_load(void)
{
    uint8_t b[3];
    if (os_appdata_read(SETTINGS_FILE, b, sizeof b) == (int)sizeof b && b[0] == SETTINGS_VERSION) {
        s_hear = b[1] < LW_HEAR_COUNT ? (lw_hear_t)b[1] : LW_HEAR_DOWN;
        s_sort = b[2] < SORT_COUNT ? (sort_t)b[2] : SORT_RECENT;
    }
}

static void settings_save(void)
{
    const uint8_t b[3] = {SETTINGS_VERSION, (uint8_t)s_hear, (uint8_t)s_sort};
    os_appdata_write(SETTINGS_FILE, b, sizeof b);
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

/* 869525000 -> "869,525" */
static const char *fmt_mhz(uint32_t hz, char *out, size_t cap)
{
    fmt_num(hz / 1e6, 3, out, cap);
    return out;
}

/* "10:42:07", or nothing while the clock has not been set. */
static void fmt_time(int64_t us, char *out, size_t cap)
{
    out[0] = '\0';
    if (!os_time_is_set()) {
        return;
    }
    const long long epoch = (long long)os_time_now() - (esp_timer_get_time() - us) / 1000000;
    char st[48];
    os_time_stamp(epoch, st, sizeof st);
    /* The stamp is the date, then the clock to the minute, "10:42" or
     * "10:42 AM"; time zones are whole minutes, so the seconds are UTC's. */
    char *colon = strrchr(st, ':');
    if (!colon || strlen(colon) < 3) {
        return;
    }
    const char *from = colon;
    while (from > st && from[-1] != ' ') {
        from--;
    }
    snprintf(out, cap, "%.*s:%02d%s", (int)(colon + 3 - from), from, (int)(epoch % 60), colon + 3);
}

static void hex_text(const uint8_t *b, size_t n, size_t max, char *out, size_t cap)
{
    size_t o = 0;
    out[0] = '\0';
    for (size_t i = 0; i < n && i < max && o + 4 < cap; i++) {
        o += (size_t)snprintf(out + o, cap - o, i ? " %02X" : "%02X", b[i]);
    }
    if (n > max && o + 5 < cap) {
        snprintf(out + o, cap - o, " …");
    }
}

static void addr_text(uint32_t addr, char *out, size_t cap)
{
    snprintf(out, cap, "%02X %02X %02X %02X", (unsigned)(addr >> 24), (unsigned)(addr >> 16 & 0xff),
        (unsigned)(addr >> 8 & 0xff), (unsigned)(addr & 0xff));
}

static const char *net_name(uint32_t addr)
{
    const char *name;
    switch (lw_net(addr, &name)) {
    case LW_NET_NAMED: return name;
    case LW_NET_PRIVATE: return T(T_NET_PRIVATE);
    default: return T(T_NET_UNKNOWN);
    }
}

typedef enum { ST_REPLY, ST_SENDING, ST_JOIN, ST_DOUBT } state_t;

static state_t dev_state(const device_t *d)
{
    if (d->doubtful) {
        return ST_DOUBT;
    }
    if (d->join) {
        return ST_JOIN;
    }
    return d->last_side == DOWN ? ST_REPLY : ST_SENDING;
}

static const int STATE_T[] = {T_REPLY, T_SENDING, T_JOIN, T_DOUBTFUL};
static const char *const STATE_MARK[] = {" " LV_SYMBOL_DOWN, " " LV_SYMBOL_UP, " " LV_SYMBOL_UP, ""};
static const uint32_t STATE_C[] = {C_DOWN, C_UP, C_UP, C_WARN};

/* ------------------------------------------------------------------ radio */

static void radio_close(void)
{
    if (s_sess) {
        os_rf_close(s_sess);
        os_chip_release((os_chip_t)s_info.os_chip, OWNER);
        s_sess = NULL;
    }
}

static void turn_take(void)
{
    const lw_turn_t t = lw_turn(s_hear, s_info.lora_sf_count, s_turns);
    s_turn_us = esp_timer_get_time();
    if (s_sess && t.up == s_turn.up && t.sfs == s_turn.sfs) {
        if (t.freq_hz == s_turn.freq_hz) {
            return;
        }
        if (os_rf_tune(s_sess, t.freq_hz) == OS_RF_OK) {
            s_turn = t;
            return;
        }
    }
    radio_close();
    s_turn = t;
    os_rf_cfg_t cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.size = sizeof cfg;
    cfg.mode = OS_RF_LORA;
    cfg.freq_hz = t.freq_hz;
    cfg.bw_hz = BW_HZ;
    cfg.sync[0] = SYNC_WORD;
    cfg.sync_bits = 8;
    cfg.lora_sfs = t.sfs;
    cfg.lora_invert_iq = !t.up;
    if (os_rf_open(s_radio, &cfg, &s_sess) == OS_RF_OK) {
        os_chip_claim((os_chip_t)s_info.os_chip, OWNER, false);
    } else {
        s_sess = NULL;
        s_replan_us = s_turn_us + 2000000; /* another job has it: try again */
    }
}

static void radio_plan(void)
{
    radio_close();
    s_radio = -1;
    s_turns = 0;
    s_radio_count = os_rf_count();
    for (int i = 0; i < s_radio_count; i++) {
        memset(&s_info, 0, sizeof s_info);
        s_info.size = sizeof s_info;
        if (os_rf_info(i, &s_info) && (s_info.modes & OS_RF_LORA)) {
            s_radio = i;
            turn_take();
            return;
        }
    }
}

/* The entry for whom a frame speaks of. With the list full, the one heard
 * longest ago gives its place, a doubtful one before the rest. */
static device_t *dev_for(const lw_frame_t *f)
{
    int old = 0;
    for (int i = 0; i < s_dev_count; i++) {
        device_t *d = &s_devs[i];
        if (d->join == f->join && (f->join ? memcmp(d->dev_eui, f->dev_eui, 8) == 0 : d->addr == f->addr)) {
            return d;
        }
        const device_t *o = &s_devs[old];
        if (i != s_detail && (old == s_detail || (d->doubtful && !o->doubtful) ||
            (d->doubtful == o->doubtful && d->last_us < o->last_us))) {
            old = i;
        }
    }
    const bool full = s_dev_count == DEVS_MAX;
    if (full && !f->sound) {
        return NULL;
    }
    device_t *d = &s_devs[full ? old : s_dev_count++];
    memset(d, 0, sizeof *d);
    d->join = f->join;
    d->addr = f->addr;
    d->doubtful = !f->sound;
    if (f->join) {
        memcpy(d->dev_eui, f->dev_eui, 8);
    }
    return d;
}

static void side_add(side_t *s, const lw_frame_t *f, int64_t t_us)
{
    if (!s->frames || (uint16_t)(f->fcnt - s->from_fcnt) >= 0x8000u) {
        s->from_fcnt = f->fcnt; /* the first, or it started again */
        s->from_us = t_us;
        s->every_s = 0;
    } else {
        const uint32_t every = lw_interval_s(s->from_fcnt, s->from_us, f->fcnt, t_us);
        s->every_s = every ? every : s->every_s;
    }
    s->frames++;
    s->last_us = t_us;
    s->f = *f;
    if (f->cmd_count || f->cmds_rest) {
        s->cmd_count = f->cmd_count;
        s->cmds_rest = f->cmds_rest;
        memcpy(s->cmd, f->cmd, sizeof s->cmd);
    }
}

static void heard(const os_rf_rec_t *rec, const uint8_t *raw, size_t len)
{
    lw_frame_t f;
    const uint8_t side = s_turn.up ? UP : DOWN;
    /* The polarity it was heard with, not the frame, says who sent it. The
     * session closes at each change, so the turn is the record's. */
    if (len > LW_FRAME_MAX || !lw_parse(raw, len, !s_turn.up, &f)) {
        return;
    }
    heard_t *h = &s_heard[s_heard_head];
    s_heard_head = (s_heard_head + 1) % FRAMES_MAX;
    if (s_heard_count < FRAMES_MAX) {
        s_heard_count++;
    }
    h->t_us = rec->t_us;
    h->side = side;
    h->sf = rec->lora_sf;
    h->crc = rec->lora_crc;
    h->rssi_x2 = rec->rssi_x2;
    h->len = (uint8_t)len;
    memcpy(h->raw, raw, len);
    s_dirty = s_dirty || s_tab == TAB_FRAMES;

    if (!f.join && !f.data) {
        return; /* it does not say whose it is */
    }
    device_t *d = dev_for(&f);
    if (!d || (!f.sound && !d->doubtful)) {
        return; /* damage does not speak for a device already known */
    }
    if (f.sound && d->doubtful) {
        memset(d, 0, sizeof *d); /* it does exist: forget the noise */
        d->addr = f.addr;
    }
    d->frames++;
    d->last_us = rec->t_us;
    d->last_side = side;
    d->sf = rec->lora_sf;
    d->rssi_x2 = rec->rssi_x2;
    d->snr_x4 = rec->snr_x4;
    if (d->bars == BARS_MAX) {
        memmove(d->bar, d->bar + 1, sizeof d->bar - sizeof d->bar[0]);
        memmove(d->bar_side, d->bar_side + 1, sizeof d->bar_side - sizeof d->bar_side[0]);
        d->bars--;
    }
    d->bar[d->bars] = rec->rssi_x2;
    d->bar_side[d->bars++] = side;
    if (f.join && f.type == LW_JOIN_REQUEST) {
        memcpy(d->join_eui, f.join_eui, 8);
        d->has_join_eui = true;
    }
    side_add(&d->side[side], &f, rec->t_us);
    s_dirty = s_dirty || s_dev_count == 1 || s_detail == (int)(d - s_devs);
}

static void radio_tick(void)
{
    static uint8_t buf[LW_FRAME_MAX + 1];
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
            s_replan_us = now + 2000000;
        }
    }
    if (s_sess && now - s_turn_us > TURN_US) {
        s_turns++;
        turn_take();
    }
    if (os_rf_count() != s_radio_count && !s_replan_us) {
        s_replan_us = now + 1000000;
    }
    if (s_replan_us && now > s_replan_us) {
        s_replan_us = 0;
        radio_plan();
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

typedef enum { A_TAB, A_DEVICE, A_HEAR, A_HEAR_SET, A_FILTER, A_ORDER, A_NET, A_SHOW, A_SORT, A_CLEAR, A_CLOSE } action_t;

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

/* -------------------------------------------------------- filter and order */

static bool filtering(void)
{
    return s_net || s_show != SHOW_ALL;
}

static bool passes_show(const device_t *d, show_t show)
{
    switch (show) {
    case SHOW_DOWN: return !d->doubtful && d->side[DOWN].frames;
    case SHOW_UP: return !d->doubtful && !d->join && d->side[UP].frames;
    case SHOW_JOIN: return d->join;
    case SHOW_DOUBT: return d->doubtful;
    default: return true;
    }
}

static bool passes_net(const device_t *d, const char *net)
{
    return !net || (!d->join && strcmp(net_name(d->addr), net) == 0);
}

static int cmp_devs(const void *pa, const void *pb)
{
    const int ia = *(const uint8_t *)pa;
    const int ib = *(const uint8_t *)pb;
    const device_t *x = &s_devs[ia];
    const device_t *y = &s_devs[ib];
    int c = 0;
    switch (s_sort) {
    case SORT_RECENT: c = (y->last_us > x->last_us) - (y->last_us < x->last_us); break;
    case SORT_SIGNAL: c = y->rssi_x2 - x->rssi_x2; break;
    case SORT_FRAMES: c = (y->frames > x->frames) - (y->frames < x->frames); break;
    case SORT_ADDRESS:
        c = (int)x->join - (int)y->join;
        c = c ? c : (x->addr > y->addr) - (x->addr < y->addr);
        c = c ? c : memcmp(x->dev_eui, y->dev_eui, 8);
        break;
    default: break;
    }
    return c ? c : ia - ib; /* then as they were first heard */
}

/* Which devices are shown and where. In the order they were first heard a new
 * one only adds a row; any other order would move under the finger with every
 * frame, so it is worked out again every few seconds, or at once when asked. */
static void order_devs(bool now)
{
    const int64_t t = esp_timer_get_time();
    if (!now && s_sort != SORT_FIRST && t - s_ordered_us < REORDER_US) {
        return;
    }
    s_ordered_us = t;
    s_shown = 0;
    for (int i = 0; i < s_dev_count; i++) {
        if (passes_show(&s_devs[i], s_show) && passes_net(&s_devs[i], s_net)) {
            s_order[s_shown++] = (uint8_t)i;
        }
    }
    qsort(s_order, (size_t)s_shown, sizeof s_order[0], cmp_devs);
}

/* --------------------------------------------------------------- the texts */

static void status_text(char *out, size_t cap)
{
    if (s_radio < 0 || !s_sess) {
        snprintf(out, cap, "%s", T(T_NO_RADIO));
        return;
    }
    int lo = 0;
    int hi = 0;
    for (int sf = 5; sf <= 12; sf++) {
        if (s_turn.sfs & 1u << sf) {
            lo = lo ? lo : sf;
            hi = sf;
        }
    }
    char mhz[16];
    char sfs[32];
    char count[48];
    if (lo == hi) {
        snprintf(sfs, sizeof sfs, "SF%d", lo);
    } else {
        snprintf(sfs, sizeof sfs, T(T_SF_TO), lo, hi);
    }
    if (filtering()) {
        snprintf(count, sizeof count, T(T_DEVICES_SHOWN), s_shown, s_dev_count);
    } else {
        snprintf(count, sizeof count, T(s_dev_count == 1 ? T_DEVICE : T_DEVICES), s_dev_count);
    }
    snprintf(out, cap, "%s · %s MHz · %s · %s", s_info.name, fmt_mhz(s_turn.freq_hz, mhz, sizeof mhz), sfs, count);
}

static void dev_title(const device_t *d, char *out, size_t cap)
{
    if (d->join) {
        snprintf(out, cap, "%s", T(T_JOIN_TITLE));
    } else {
        addr_text(d->addr, out, cap);
    }
}

static void row_sub_text(const device_t *d, char *out, size_t cap)
{
    char ago[24];
    fmt_ago(d->last_us, ago, sizeof ago);
    if (d->join) {
        snprintf(out, cap, "DevEUI …%02X %02X · SF%u · %s", d->dev_eui[6], d->dev_eui[7], d->sf, ago);
    } else {
        snprintf(out, cap, "%s · SF%u · %s", net_name(d->addr), d->sf, ago);
    }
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
    lv_obj_add_event_cb(row, act_cb, LV_EVENT_PRESSED, ACT(A_DEVICE, slot));
    lv_obj_add_event_cb(row, act_cb, LV_EVENT_CLICKED, ACT(A_DEVICE, slot));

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
    r->dev = -1;
    r->drawn = -1;
}

static void row_fill(row_t *r, int dev)
{
    const device_t *d = &s_devs[dev];
    char s[96];
    r->dev = dev;
    dev_title(d, s, sizeof s);
    set_text(r->title, s);
    row_sub_text(d, s, sizeof s);
    set_text(r->sub, s);
    fmt_num(d->rssi_x2 / 2.0, 0, s, sizeof s);
    snprintf(s + strlen(s), sizeof s - strlen(s), " dBm");
    set_text(r->rssi, s);
    const state_t st = dev_state(d);
    if ((int)st != r->drawn) {
        r->drawn = (int)st;
        snprintf(s, sizeof s, "%s%s", T(STATE_T[st]), STATE_MARK[st]);
        lv_label_set_text(r->state, s);
        lv_obj_set_style_text_color(r->state, lv_color_hex(STATE_C[st]), LV_PART_MAIN);
        lv_obj_set_style_bg_color(r->bar, lv_color_hex(STATE_C[st]), LV_PART_MAIN);
    }
}

/* The rows brought up to date, one for each device shown. */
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

static const int SHOW_T[SHOW_COUNT] = {T_F_ALL, T_REPLIES, T_SENDINGS, T_JOINS, T_DOUBTFULS};

/* What is listened to, the filter and the order, each on the chip that
 * changes it. */
static void list_chips(lv_obj_t *r)
{
    static const int HEAR_T[LW_HEAR_COUNT] = {T_REPLIES, T_SENDINGS, T_TURNS};
    static const int SORT_T[SORT_COUNT] = {T_SORT, T_SIGNAL, T_TAB_FRAMES, T_ADDRESS, T_FIRST};
    char s[96];
    snprintf(s, sizeof s, "%s " LV_SYMBOL_DOWN, T(HEAR_T[s_hear]));
    lv_obj_set_style_pad_hor(chip(r, s, A_HEAR, 0, false), 16, LV_PART_MAIN);
    if (!s_dev_count) {
        return;
    }
    const char *by = s_net ? s_net : T(SHOW_T[s_show]);
    snprintf(s, sizeof s, "%s%s", filtering() ? by : T(T_FILTER), s_net && s_show != SHOW_ALL ? " +1" : "");
    lv_obj_set_style_pad_hor(chip(r, s, A_FILTER, 0, filtering()), 16, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(chip(r, T(SORT_T[s_sort]), A_ORDER, 0, s_sort != SORT_RECENT), 16, LV_PART_MAIN);
}

static void build_devices(lv_obj_t *page)
{
    lv_obj_t *list = scroller(page);
    if (s_dev_count == 0) {
        lv_obj_t *c = card(list);
        text(c, T(T_LISTENING), &aether_font_26, C_TEXT);
        wrap_text(c, T(s_hear == LW_HEAR_UP ? T_LISTENING_UP : T_LISTENING_SUB), &aether_font_20, C_DIM);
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

static void hear_paint(void)
{
    for (int i = 0; i < LW_HEAR_COUNT; i++) {
        const bool on = (int)s_hear == i;
        lv_obj_set_style_border_color(s_hear_dot[i], lv_color_hex(on ? C_ACCENT : C_DIM), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(lv_obj_get_child(s_hear_dot[i], 0), on ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
    }
}

/* A sheet can fill the screen, with no edge left to tap outside it. */
static void close_button(lv_obj_t *c)
{
    lv_obj_t *b = lv_button_create(c);
    lv_obj_set_style_bg_color(b, lv_color_hex(C_BTN), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(b, 16, LV_PART_MAIN);
    lv_obj_set_size(b, lv_pct(100), OS_ROW_MIN);
    lv_obj_add_event_cb(b, act_cb, LV_EVENT_CLICKED, ACT(A_CLOSE, 0));
    lv_obj_center(text(b, T(T_CLOSE), &aether_font_26, C_TEXT));
}

static void hear_open(void)
{
    static const int NAME_T[LW_HEAR_COUNT] = {T_W_DOWN, T_W_UP, T_W_BOTH};
    lv_obj_t *c = sheet_open(T_WHAT);
    for (int i = 0; i < LW_HEAR_COUNT; i++) {
        lv_obj_t *r = flex(c, LV_FLEX_FLOW_ROW, 20);
        lv_obj_set_clickable(r, true);
        lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_min_height(r, s_wide ? 76 : OS_ROW_MIN, LV_PART_MAIN); /* sideways, all of it fits */
        lv_obj_set_style_pad_ver(r, s_wide ? 0 : 8, LV_PART_MAIN);
        lv_obj_add_event_cb(r, act_cb, LV_EVENT_CLICKED, ACT(A_HEAR_SET, i));
        lv_obj_t *dot = box(r, 0, 18);
        lv_obj_set_clickable(dot, false);
        lv_obj_set_style_bg_opa(dot, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(dot, 4, LV_PART_MAIN);
        lv_obj_set_size(dot, 36, 36);
        lv_obj_t *in = box(dot, C_ACCENT, 9);
        lv_obj_set_clickable(in, false);
        lv_obj_set_size(in, 18, 18);
        lv_obj_center(in);
        s_hear_dot[i] = dot;

        lv_obj_t *col = flex(r, LV_FLEX_FLOW_COLUMN, 4);
        lv_obj_set_width(col, LV_SIZE_CONTENT);
        lv_obj_set_flex_grow(col, 1);
        wrap_text(col, T(NAME_T[i]), &aether_font_26, C_TEXT);
        char s[160];
        char f[3][16];
        if (i == LW_HEAR_DOWN) {
            snprintf(s, sizeof s, T(T_W_DOWN_SUB), fmt_mhz(LW_FREQ_DOWN, f[0], sizeof f[0]));
        } else if (i == LW_HEAR_UP) {
            snprintf(s, sizeof s, T(T_W_UP_SUB), fmt_mhz(LW_FREQ_UP[0], f[0], sizeof f[0]),
                fmt_mhz(LW_FREQ_UP[1], f[1], sizeof f[1]), fmt_mhz(LW_FREQ_UP[2], f[2], sizeof f[2]));
        } else {
            snprintf(s, sizeof s, "%s", T(T_W_BOTH_SUB));
        }
        wrap_text(col, s, &aether_font_20, C_DIM);
    }
    hear_paint();
    wrap_text(c, T(T_PAUSES_MESH), &aether_font_20, C_DIM);
    close_button(c);
}

static void filter_paint(void)
{
    for (int i = 0; i <= s_net_picks; i++) {
        const char *net = i ? s_net_pick[i - 1] : NULL;
        chip_paint(s_net_chip[i], net == s_net || (net && s_net && strcmp(net, s_net) == 0));
    }
    for (int i = 0; i < SHOW_COUNT; i++) {
        chip_paint(s_show_chip[i], (int)s_show == i);
    }
}

/* The networks heard so far; the one chosen stays among them. */
static void nets_pick(void)
{
    s_net_picks = 0;
    if (s_net) {
        s_net_pick[s_net_picks++] = s_net;
    }
    for (int i = 0; i < s_dev_count && s_net_picks < NETS_MAX; i++) {
        if (s_devs[i].join) {
            continue;
        }
        const char *net = net_name(s_devs[i].addr);
        bool known = false;
        for (int k = 0; k < s_net_picks; k++) {
            known = known || strcmp(s_net_pick[k], net) == 0;
        }
        if (!known) {
            s_net_pick[s_net_picks++] = net;
        }
    }
}

/* What there is to choose from, each with how many. */
static void filter_open(void)
{
    nets_pick();
    lv_obj_t *c = sheet_open(T_FILTER);
    char s[96];
    group(c, T(T_F_KIND));
    lv_obj_t *r = chips(c);
    for (int k = 0; k < SHOW_COUNT; k++) {
        int n = 0;
        for (int i = 0; i < s_dev_count; i++) {
            n += passes_show(&s_devs[i], (show_t)k);
        }
        snprintf(s, sizeof s, "%s · %d", T(SHOW_T[k]), n);
        s_show_chip[k] = chip(r, s, A_SHOW, k, false);
    }
    group(c, T(T_F_NET));
    r = chips(c);
    for (int k = 0; k <= s_net_picks; k++) {
        const char *net = k ? s_net_pick[k - 1] : NULL;
        int n = 0;
        for (int i = 0; i < s_dev_count; i++) {
            n += passes_net(&s_devs[i], net);
        }
        snprintf(s, sizeof s, "%s · %d", net ? net : T(T_F_ALL_NETS), n);
        s_net_chip[k] = chip(r, s, A_NET, k, false);
    }
    filter_paint();
    close_button(c);
}

static void sort_open(void)
{
    static const int SORT_T[SORT_COUNT] = {T_BY_RECENT, T_BY_SIGNAL, T_BY_FRAMES, T_ADDRESS, T_BY_FIRST};
    lv_obj_t *r = chips(sheet_open(T_SORT));
    for (int i = 0; i < SORT_COUNT; i++) {
        chip(r, T(SORT_T[i]), A_SORT, i, (int)s_sort == i);
    }
}

/* ------------------------------------------------------------------ frames */

static void frame_card(lv_obj_t *list, const heard_t *h)
{
    lw_frame_t f;
    lw_parse(h->raw, h->len, h->side == DOWN, &f);
    lv_obj_t *c = card(list);
    lv_obj_set_style_pad_all(c, 16, LV_PART_MAIN);
    lv_obj_t *r = flex(c, LV_FLEX_FLOW_ROW, 16);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    char s[128];
    state_t st = h->side == DOWN ? ST_REPLY : ST_SENDING;
    if (!f.sound) {
        st = ST_DOUBT;
    } else if (f.join) {
        st = ST_JOIN;
    }
    if (f.data) {
        addr_text(f.addr, s, sizeof s);
    } else if (f.join) {
        snprintf(s, sizeof s, "%s", T(T_JOIN_TITLE));
    } else {
        snprintf(s, sizeof s, "%s", T(f.sound ? T_JOIN_ACCEPT : T_NOT_LORAWAN));
    }
    text(r, s, &aether_font_26, C_TEXT);
    fmt_time(h->t_us, s, sizeof s);
    if (!s[0]) {
        fmt_ago(h->t_us, s, sizeof s);
    }
    text(r, s, &aether_font_20, f.sound ? C_DIM : C_WARN);

    char rssi[24];
    fmt_rssi(h->rssi_x2, rssi, sizeof rssi);
    const char *crc = "";
    if (h->crc == 1) {
        crc = T(T_CRC_OK);
    } else if (h->crc == 0 && !f.sound) {
        crc = T(T_CRC_NONE);
    }
    snprintf(s, sizeof s, "%s%s · SF%u · %s%s%s · %u bytes", T(STATE_T[st]), STATE_MARK[st], h->sf, rssi,
        crc[0] ? " · " : "", crc, h->len);
    wrap_text(c, s, &aether_font_20, C_DIM);
    if (f.sound && f.type == LW_JOIN_ACCEPT) {
        wrap_text(c, T(T_JOIN_ACCEPT_SUB), &aether_font_20, C_DIM);
    }
    char hx[160];
    hex_text(h->raw, h->len, s_wide ? 40 : 32, hx, sizeof hx);
    wrap_text(c, hx, &aether_font_20, C_DIM);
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
        frame_card(list, &s_heard[(s_heard_head - 1 - k + FRAMES_MAX) % FRAMES_MAX]);
    }
}

/* ------------------------------------------------------------------ detail */

/* The last signals, -140 to -60 dBm from the bottom up. */
static void signal_bars(lv_obj_t *parent, const device_t *d)
{
    enum { H = 72, H_MIN = 8 };
    lv_obj_t *r = flex(parent, LV_FLEX_FLOW_ROW, 8);
    lv_obj_set_height(r, H + 8);
    lv_obj_set_style_pad_top(r, 8, LV_PART_MAIN);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    for (int i = 0; i < BARS_MAX; i++) {
        /* Places not filled yet keep the width of the others. */
        lv_obj_t *b = box(r, i < d->bars && d->bar_side[i] == UP ? C_UP : C_DOWN, 4);
        lv_obj_set_clickable(b, false);
        lv_obj_set_flex_grow(b, 1);
        int h = i < d->bars ? H_MIN + (d->bar[i] / 2 + 140) * (H - H_MIN) / 80 : H_MIN;
        h = h < H_MIN ? H_MIN : h;
        lv_obj_set_height(b, h > H ? H : h);
        lv_obj_set_style_bg_opa(b, i < d->bars ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
    }
}

static void eui_text(const uint8_t *e, char *out, size_t cap)
{
    hex_text(e, 8, 8, out, cap);
}

static void side_card(lv_obj_t *list, const side_t *s, int title)
{
    lv_obj_t *c = card(list);
    text(c, T(title), &aether_font_20, C_DIM);
    char v[96];
    char ago[24];
    fmt_time(s->last_us, v, sizeof v);
    fmt_ago(s->last_us, ago, sizeof ago);
    snprintf(v + strlen(v), sizeof v - strlen(v), "%s%s", v[0] ? ", " : "", ago);
    pair(c, T(T_HOUR), v);
    snprintf(v, sizeof v, "%u", (unsigned)s->f.fcnt);
    pair(c, T(T_COUNTER), v);
    if (s->every_s) {
        if (s->every_s < 120) {
            snprintf(v, sizeof v, T(T_EVERY_S), (int)s->every_s);
        } else {
            snprintf(v, sizeof v, T(T_EVERY_M), (int)((s->every_s + 30) / 60));
        }
        pair(c, T(T_INTERVAL), v);
    }
    if (s->f.port > 0) {
        snprintf(v, sizeof v, "%d", (int)s->f.port);
        pair(c, T(T_PORT), v);
    }
    if (s->f.port < 0) {
        snprintf(v, sizeof v, "%s", T(s->f.ack ? T_ONLY_ACK : T_NONE));
    } else if (s->f.port && s->f.payload_len == 1) {
        snprintf(v, sizeof v, "%s", T(T_PAYLOAD_ONE));
    } else {
        snprintf(v, sizeof v, T(s->f.port ? T_PAYLOAD : T_ONLY_CMDS), (int)s->f.payload_len);
    }
    pair(c, T(T_CONTENT), v);
}

/* What a command says, for those that say something about the network or the
 * device; the bytes it carries for the rest. */
static void cmd_text(const lw_cmd_t *c, bool up, char *out, size_t cap)
{
    if (!up && c->cid == 0x02) {
        snprintf(out, cap, T(c->p[1] == 1 ? T_CMD_LINK_ONE : T_CMD_LINK), (int)c->p[1], (int)c->p[0]);
        return;
    }
    if (!up && c->cid == 0x03) {
        /* Transmit power 0 is Europe's most, 16 dBm; each step takes 2 off. */
        int bw = 0;
        const int sf = lw_eu_sf(c->p[0] >> 4, &bw);
        const int power = c->p[0] & 0x0F;
        if (sf && bw == 125 && power <= 7) {
            snprintf(out, cap, T(T_CMD_ADR), sf, 16 - 2 * power);
            return;
        }
    }
    if (up && c->cid == 0x06) {
        /* The margin is a six-bit signed number. */
        const int margin = (c->p[1] & 0x1F) - (c->p[1] & 0x20);
        if (c->p[0] >= 1 && c->p[0] <= 254) {
            snprintf(out, cap, T(T_CMD_STATUS), (c->p[0] * 100 + 127) / 254, margin);
        } else {
            snprintf(out, cap, T(T_CMD_MARGIN), margin);
        }
        return;
    }
    hex_text(c->p, c->len, sizeof c->p, out, cap);
}

static void cmds_card(lv_obj_t *list, const side_t *s, bool up)
{
    if (!s->cmd_count && !s->cmds_rest) {
        return;
    }
    lv_obj_t *c = card(list);
    text(c, T(up ? T_CMDS_UP : T_CMDS_DOWN), &aether_font_20, C_DIM);
    for (int i = 0; i < s->cmd_count; i++) {
        char v[96];
        cmd_text(&s->cmd[i], up, v, sizeof v);
        pair(c, lw_cmd_name(s->cmd[i].cid, up), v);
    }
    if (s->cmds_rest) {
        wrap_text(c, T(T_CMDS_REST), &aether_font_20, C_DIM);
    }
}

static void build_detail(lv_obj_t *page, const device_t *d)
{
    lv_obj_t *list = scroller(page);
    char s[160];
    char frames[40];
    dev_title(d, s, sizeof s);
    wrap_text(list, s, &aether_font_32, C_TEXT);
    snprintf(frames, sizeof frames, T(d->frames == 1 ? T_FRAME : T_FRAMES), (int)d->frames);
    const char *net = NULL;
    if (!d->join && lw_net(d->addr, &net) == LW_NET_NAMED) {
        snprintf(s, sizeof s, T(T_PREFIX), net);
    } else {
        snprintf(s, sizeof s, "%s", d->join ? "" : net_name(d->addr));
    }
    snprintf(s + strlen(s), sizeof s - strlen(s), "%s%s", s[0] ? " · " : "", frames);
    wrap_text(list, s, &aether_font_20, C_DIM);
    if (d->doubtful) {
        wrap_text(card(list), T(T_DOUBT_NOTE), &aether_font_20, C_WARN);
    }

    lv_obj_t *c = card(list);
    text(c, T(T_SIGNAL), &aether_font_20, C_DIM);
    char rssi[24];
    char snr[16];
    fmt_rssi(d->rssi_x2, rssi, sizeof rssi);
    fmt_num(d->snr_x4 / 4.0, 1, snr, sizeof snr);
    snprintf(s, sizeof s, "%s · SNR %s dB", rssi, snr);
    pair(c, T(T_LAST), s);
    snprintf(s, sizeof s, "SF%u · 125 kHz", d->sf);
    pair(c, "SF", s);
    signal_bars(c, d);

    if (d->join) {
        c = card(list);
        eui_text(d->dev_eui, s, sizeof s);
        pair(c, "DevEUI", s);
        if (d->has_join_eui) {
            eui_text(d->join_eui, s, sizeof s);
            pair(c, "JoinEUI", s);
        }
        fmt_ago(d->last_us, s, sizeof s);
        pair(c, T(T_LAST), s);
        return;
    }
    /* The way it was last heard comes first. */
    for (int k = 0; k < SIDES; k++) {
        const int side = k ? !d->last_side : d->last_side;
        if (d->side[side].frames) {
            side_card(list, &d->side[side], side == DOWN ? T_LAST_DOWN : T_LAST_UP);
            cmds_card(list, &d->side[side], side == UP);
        }
    }
    if (!d->doubtful) {
        wrap_text(list, T(T_ADDR_NOTE), &aether_font_20, C_DIM);
    }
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
    s_wide = lv_obj_get_width(s_root) > lv_obj_get_height(s_root);

    lv_obj_t *page = box(s_root, 0, 0);
    lv_obj_set_style_bg_opa(page, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_clickable(page, false);
    lv_obj_set_size(page, lv_pct(100), lv_pct(100));
    lv_obj_set_style_pad_hor(page, 32, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(page, s_wide ? 8 : 16, LV_PART_MAIN);
    lv_obj_set_style_pad_row(page, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);

    if (s_detail >= 0 && s_detail < s_dev_count) {
        build_detail(page, &s_devs[s_detail]);
        return;
    }
    s_detail = -1;
    order_devs(true);
    lv_obj_t *tabs = chips(page);
    lv_obj_set_style_pad_top(tabs, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(chip(tabs, T(T_TAB_DEVICES), A_TAB, TAB_DEVICES, s_tab == TAB_DEVICES), 16, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(chip(tabs, T(T_TAB_FRAMES), A_TAB, TAB_FRAMES, s_tab == TAB_FRAMES), 16, LV_PART_MAIN);
    if (s_tab == TAB_DEVICES && s_wide) {
        /* Sideways the height is short: on the tabs' row, at its far end. */
        lv_obj_t *gap = flex(tabs, LV_FLEX_FLOW_ROW, 0);
        lv_obj_set_width(gap, 1);
        lv_obj_set_flex_grow(gap, 1);
        list_chips(tabs);
    }
    char st[160];
    status_text(st, sizeof st);
    s_status = wrap_text(page, st, &aether_font_20, C_DIM);
    if (s_tab == TAB_DEVICES && !s_wide) {
        list_chips(chips(page));
    }
    if (s_tab == TAB_FRAMES) {
        build_frames(page);
    } else {
        build_devices(page);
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

/* Each second: the turn, the count, the ages, the signals and the devices
 * that came, in place. */
static void refresh_in_place(void)
{
    if (s_tab == TAB_DEVICES && s_detail < 0) {
        order_devs(false);
        if (s_dev_count > 0 && (s_shown == 0) != (s_list == NULL)) {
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
    const int v = (int)(c & 0xffff);
    switch ((action_t)(c >> 16)) {
    case A_TAB: s_tab = v; break;
    case A_DEVICE:
        /* The row can be another device's by the time the finger lifts. */
        if (lv_event_get_code(e) == LV_EVENT_PRESSED) {
            s_pressed = s_rows[v].dev;
            return;
        }
        s_detail = s_pressed >= 0 ? s_pressed : s_rows[v].dev;
        s_pressed = -1;
        break;
    case A_HEAR: hear_open(); return;
    case A_HEAR_SET:
        if ((int)s_hear != v) {
            s_hear = (lw_hear_t)v;
            settings_save();
            hear_paint();
            radio_plan();
        }
        break;
    case A_FILTER: filter_open(); return;
    case A_ORDER: sort_open(); return;
    case A_NET:
        s_net = v ? s_net_pick[v - 1] : NULL;
        filter_paint();
        break;
    case A_SHOW:
        s_show = (show_t)v;
        filter_paint();
        break;
    case A_CLEAR:
        s_net = NULL;
        s_show = SHOW_ALL;
        break;
    case A_SORT:
        s_sort = (sort_t)v;
        settings_save();
        os_modal_close();
        break;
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
    s_tab = TAB_DEVICES;
    s_detail = -1;
    s_dev_count = 0;
    s_heard_head = s_heard_count = 0;
    s_net = NULL;
    s_show = SHOW_ALL;
    s_shown = 0;
    s_pressed = s_return_to = -1;
    s_radio = -1;
    s_replan_us = 0;
    s_devs = calloc(DEVS_MAX, sizeof *s_devs);
    s_rows = calloc(DEVS_MAX, sizeof *s_rows);
    s_heard = calloc(FRAMES_MAX, sizeof *s_heard);
    settings_load();
    const bool ready = s_devs && s_rows && s_heard;
    if (ready) {
        radio_plan();
    }
    render();
    lv_obj_add_event_cb(root, on_resize, LV_EVENT_SIZE_CHANGED, NULL);
    if (ready) {
        s_tick = lv_timer_create(tick_cb, TICK_MS, NULL);
    }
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
    radio_close();
    free(s_devs);
    free(s_rows);
    free(s_heard);
    s_devs = NULL;
    s_rows = NULL;
    s_list = NULL;
    s_heard = NULL;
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

/* Its name, icon and colour are in apps/lorawan/manifest.json. */
static const aether_app_t APP = {
    .api = AETHER_API,
    .on_create = on_create,
    .on_destroy = on_destroy,
    .on_back = on_back,
};
AETHER_APP(APP) // NOLINT(bugprone-casting-through-void): the SDK's entry macro; C has no reinterpret_cast
