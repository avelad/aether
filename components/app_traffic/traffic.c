/*
 * app_traffic — Air traffic: every aircraft the device can hear, in one list.
 *
 * Two receivers feed it. The co-processor hears Remote ID (drones), beside
 * anything else; the LR2021, where one is fitted, hears ONE of ADS-B, FLARM
 * with ADS-L, or FANET (svc_air.h says why one); V1's SX1262 hears ADS-B. The
 * header's button names what is listening and opens «What to listen to», a
 * sheet with the Remote ID switch and the LoRa radio's choice. Nothing is
 * saved to the card.
 *
 * The same app on every board: a board without a LoRa radio that hears
 * aircraft shows Remote ID alone, and the sheet has only its switch.
 *
 * The shell knows no protocol. Each source turns its table into items
 * (traffic_internal.h) and owns its detail; this sorts them, keeps one
 * reconciled row per item, and draws them on the radar.
 *
 * Designed from a mockup (list, radar, monitor, sheet, landscape); mockups do
 * not live in the repo.
 */
#include "app_traffic.h"
#include "traffic_internal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "lvgl.h"

#include "aether_font.h"
#include "aether_icons.h"
#include "adsb.h"
#include "board.h"
#include "esp_attr.h"
#include "os_core.h"
#include "os_empty.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_metrics.h"
#include "os_modal.h"
#include "os_notify.h"
#include "os_power.h"
#include "os_svc.h"
#include "rid_table.h"
#include "svc_adsb.h"
#include "svc_air.h"
#include "svc_gnss.h"
#include "svc_scan.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#include "app_traffic_i18n_T.inc"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}

/* V1 can carry an SX1262 in place of the LR2021. It hears ADS-B alone
 * (board.h), and the screen names it. V2 and the AIR carry the LR2021 only
 * and compile none of this; the simulator keeps it for its V1. */
#ifndef AETHER_SIM
#include "sdkconfig.h"
#endif
#if defined(AETHER_SIM) || (defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4) && \
                               !defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2))
#define TRAFFIC_HAS_SX1262 1
#include "app_traffic_i18n_S.inc"

static bool sx1262(void)
{
    return board_lora_kind() == BOARD_LORA_SX1262;
}
/* T(), for the strings that name the LoRa radio. */
static const char *T_LR(int t_id, int s_id)
{
    if (!sx1262()) {
        return T(t_id);
    }
    const char *s = S_STR[os_i18n_lang()][s_id];
    return s ? s : S_STR[OS_LANG_EN][s_id];
}
#else
#define TRAFFIC_HAS_SX1262 0
#define T_LR(t_id, s_id) T(t_id)
#endif
static const char *traffic_name(void)
{
    return T(T_NAME);
}

bool traffic_reference(double *lat, double *lon)
{
    return svc_adsb_reference(lat, lon);
}

/* --------------------------------------------------------------- palette */

#define C_TEXT   0xe6edf3
#define C_DIM    0x98a5b4
#define C_CARD   0x161b22
#define C_EDGE   0x29323e
#define C_ACCENT 0x1f6feb
#define C_AMBER  0xf0b849
#define C_RED    0xff7b72

/* The source's tag on a row: a name, and a colour to find it by. */
static const char *const SRC_TAG[TR_SRC_COUNT] = {"RID", "ADS-B", "FLARM", "ADS-L", "FANET"};
static const uint32_t SRC_COLOUR[TR_SRC_COUNT] = {0xb4373b, 0x1f5fbf, 0x9a6a00, 0x1f7f73, 0x5b55c9};
static const int MARK_NAME[] = {
    [AIR_MARK_UNKNOWN] = T_KIND_UNKNOWN,
    [AIR_MARK_PLANE] = T_KIND_PLANE,
    [AIR_MARK_HELI] = T_KIND_ROTOR,
    [AIR_MARK_DRONE] = T_KIND_DRONE,
    [AIR_MARK_GLIDER] = T_KIND_GLIDER,
    [AIR_MARK_PARAGLIDER] = T_KIND_PARAGLIDER,
    [AIR_MARK_HANG_GLIDER] = T_KIND_HANG_GLIDER,
    [AIR_MARK_BALLOON] = T_KIND_BALLOON,
    [AIR_MARK_PARACHUTE] = T_KIND_PARACHUTE,
};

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

/* ------------------------------------------------------------------ state */

#define MAX_ITEMS (RID_MAX + ADSB_MAX + SVC_AIR_MAX)
enum {
    TAB_LIST,
    TAB_RADAR,
    TAB_MONITOR
};
enum {
    DEFAULT_RANGE_LEVEL = 6
};
static const int RANGE_KM[] = {1, 2, 5, 10, 20, 25, 50, 75, 100, 150, 200, 300, 400};

static lv_obj_t *s_root, *s_header, *s_body, *s_list, *s_radar_box, *s_radar, *s_monitor;
static lv_obj_t *s_inline, *s_note, *s_src, *s_src_label;
static lv_obj_t *s_tab[3];
static lv_obj_t *s_range_value, *s_radar_note, *s_empty;
static lv_obj_t *s_radar_hint, *s_gnss_on;
static lv_timer_t *s_tick;
static bool s_wide, s_gnss_held;
static int s_tab_on = TAB_LIST;
static int32_t s_range_level = DEFAULT_RANGE_LEVEL;

EXT_RAM_BSS_ATTR static tr_item_t s_items[MAX_ITEMS];
static size_t s_item_n;

typedef struct {
    uint8_t src;
    uint32_t id;
    char key[24];
    lv_obj_t *row, *marker, *title, *tag, *sub, *alt, *where;
    air_mark_t mark;
    uint32_t colour;
    bool live;
} trow_t;
EXT_RAM_BSS_ATTR static trow_t s_rows[MAX_ITEMS];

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
    lv_label_set_text(l, "");
    return l;
}

static void set_text(lv_obj_t *l, const char *s)
{
    if (l && strcmp(lv_label_get_text(l), s) != 0) {
        lv_label_set_text(l, s);
    }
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
    if (b) {
        lv_obj_set_style_bg_color(b, lv_color_hex(on ? C_ACCENT : 0x21262d), LV_PART_MAIN);
    }
}

/* What the LR2021 is set to, in the sheet's own words. */
static const char *lr_name(svc_air_lr_t lr)
{
    switch (lr) {
    case SVC_AIR_LR_ADSB:
        return "ADS-B";
    case SVC_AIR_LR_FSK:
        return T(T_FSK);
    case SVC_AIR_LR_FANET:
        return "FANET";
    default:
        return T(T_NOTHING);
    }
}

static bool rid_on(void)
{
    return os_radio_on(OS_RADIO_RID);
}

/* ---------------------------------------------------------------- sheet */

static lv_obj_t *s_sheet_rid, *s_sheet_wifi, *s_sheet_lr[SVC_AIR_LR_COUNT];

static void refresh(void);

static void sheet_paint(void)
{
    if (!os_modal_is_open() || !s_sheet_rid) {
        return;
    }
    if (rid_on()) {
        lv_obj_add_state(s_sheet_rid, LV_STATE_CHECKED);
    } else {
        lv_obj_remove_state(s_sheet_rid, LV_STATE_CHECKED);
    }
    lv_obj_set_hidden(s_sheet_wifi, rid_on() || !os_radio_on(OS_RADIO_WIFI));
    for (int i = 0; i < SVC_AIR_LR_COUNT; i++) {
        if (!s_sheet_lr[i]) {
            continue;
        }
        lv_obj_t *check = lv_obj_get_child(s_sheet_lr[i], 1);
        lv_obj_set_style_opa(check, (int)svc_air_lr() == i ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
    }
}

static void sheet_rid_cb(lv_event_t *e)
{
    os_haptic_tick();
    os_radio_set(OS_RADIO_RID, lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
    sheet_paint();
    refresh();
}

static void sheet_lr_cb(lv_event_t *e)
{
    os_haptic_tick();
    svc_air_set_lr((svc_air_lr_t)(intptr_t)lv_event_get_user_data(e));
    sheet_paint();
    refresh();
}

static lv_obj_t *sheet_row(lv_obj_t *parent)
{
    lv_obj_t *r = lv_obj_create(parent);
    /* A fixed 48 dp, not SIZE_CONTENT plus a minimum: flex places the track
     * in the content height, so the extra the minimum adds would all fall
     * below the label and the switch instead of around them. */
    lv_obj_set_size(r, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(r, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(r, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(r, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(r, false);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return r;
}

static lv_obj_t *sheet_caption(lv_obj_t *parent, const char *s)
{
    lv_obj_t *l = text(parent, &aether_font_20, C_DIM);
    lv_label_set_text(l, s);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_pad_hor(l, 8, LV_PART_MAIN);
    return l;
}

static void sheet_open(lv_event_t *e)
{
    (void)e;
    os_haptic_tick();
    memset(s_sheet_lr, 0, sizeof s_sheet_lr);
    lv_obj_t *card = os_modal_open(OS_MODAL_SHEET);
    lv_obj_set_style_pad_row(card, 8, LV_PART_MAIN);
    lv_obj_t *title = text(card, &aether_font_26, C_TEXT);
    lv_label_set_text(title, T(T_SOURCES));
    lv_obj_set_style_pad_hor(title, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(title, 4, LV_PART_MAIN);

    /* Remote ID first: it is the co-processor's and runs beside any of the rest. */
    lv_obj_t *r = sheet_row(card);
    lv_obj_set_clickable(r, false);
    lv_obj_t *l = text(r, &aether_font_26, C_TEXT);
    lv_label_set_text(l, "Remote ID");
    s_sheet_rid = lv_switch_create(r);
    lv_obj_add_event_cb(s_sheet_rid, sheet_rid_cb, LV_EVENT_VALUE_CHANGED, NULL);
    s_sheet_wifi = sheet_caption(card, T(T_WIFI_OFF));
    lv_obj_set_style_text_color(s_sheet_wifi, lv_color_hex(C_AMBER), LV_PART_MAIN);

    if (svc_air_lr_available()) {
        lv_obj_t *head = sheet_caption(card, T_LR(T_LR_GROUP, S_LR_GROUP));
        lv_obj_set_style_pad_top(head, 16, LV_PART_MAIN);
        static const svc_air_lr_t ORDER[] = {
            SVC_AIR_LR_OFF, SVC_AIR_LR_ADSB, SVC_AIR_LR_FSK, SVC_AIR_LR_FANET};
        for (size_t i = 0; i < sizeof ORDER / sizeof ORDER[0]; i++) {
            const svc_air_lr_t lr = ORDER[i];
#if TRAFFIC_HAS_SX1262
            if (sx1262() && lr != SVC_AIR_LR_OFF && lr != SVC_AIR_LR_ADSB) {
                continue;
            }
#endif
            lv_obj_t *row = sheet_row(card);
            lv_obj_add_event_cb(row, sheet_lr_cb, LV_EVENT_CLICKED, (void *)(intptr_t)lr);
            lv_label_set_text(text(row, &aether_font_26, C_TEXT), lr_name(lr));
            lv_obj_t *check = text(row, &aether_font_26, 0x4c8dff);
            lv_label_set_text(check, LV_SYMBOL_OK);
            s_sheet_lr[lr] = row;
        }
        sheet_caption(card, T(T_LR_SESSION));
    }
    sheet_paint();
}

/* ------------------------------------------------------------------- list */

static void row_clicked(lv_event_t *e)
{
    const trow_t *r = lv_event_get_user_data(e);
    os_haptic_tick();
    switch (r->src) {
    case TR_RID:
        traffic_rid_open(r->key);
        break;
    case TR_ADSB:
        traffic_adsb_open(r->id);
        break;
    case TR_FLARM:
        traffic_868_open(SVC_AIR_FLARM, r->id);
        break;
    case TR_ADSL:
        traffic_868_open(SVC_AIR_ADSL, r->id);
        break;
    default:
        traffic_868_open(SVC_AIR_FANET, r->id);
        break;
    }
}

static bool row_is(const trow_t *r, const tr_item_t *it)
{
    if (!r->row || r->src != it->src) {
        return false;
    }
    return it->src == TR_RID ? strcmp(r->key, it->key) == 0 : r->id == it->id;
}

static trow_t *row_find(const tr_item_t *it)
{
    for (size_t i = 0; i < MAX_ITEMS; i++) {
        if (row_is(&s_rows[i], it)) {
            return &s_rows[i];
        }
    }
    return NULL;
}

static void row_marker_draw(lv_event_t *e)
{
    const trow_t *r = lv_event_get_user_data(e);
    if (r->mark == AIR_MARK_UNKNOWN) {
        return;
    }
    lv_area_t a;
    lv_obj_get_coords(r->marker, &a);
    air_mark_draw(lv_event_get_layer(e), a.x1 + AIR_MARK_SIZE / 2, a.y1 + AIR_MARK_SIZE / 2, AIR_MARK_SIZE,
        r->mark, AIR_MARK_NO_TRACK, r->colour, false);
}

static lv_obj_t *row_line(lv_obj_t *row)
{
    lv_obj_t *line = plain(row);
    lv_obj_set_size(line, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(line, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(line, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(line, 10, LV_PART_MAIN);
    return line;
}

static lv_obj_t *row_text(lv_obj_t *line, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *label = text(line, font, colour);
    lv_obj_set_size(label, 0, lv_font_get_line_height(font));
    lv_obj_set_flex_grow(label, 1);
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
    return label;
}

static void row_build(trow_t *r, lv_obj_t *parent)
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
    lv_obj_set_style_pad_row(row, 6, LV_PART_MAIN);
    lv_obj_set_scrollable(row, false);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_add_event_cb(row, row_clicked, LV_EVENT_CLICKED, r);

    /* Both lines span the card. A long altitude cannot squeeze the metadata. */
    lv_obj_t *primary = row_line(row);
    r->marker = plain(primary);
    lv_obj_set_size(r->marker, AIR_MARK_SIZE, AIR_MARK_SIZE);
    lv_obj_set_hidden(r->marker, true);
    lv_obj_add_event_cb(r->marker, row_marker_draw, LV_EVENT_DRAW_MAIN, r);
    r->title = row_text(primary, &aether_font_26, 0xffffff);
    r->alt = text(primary, &aether_font_26, C_TEXT);

    lv_obj_t *line = row_line(row);
    r->tag = text(line, &aether_font_16, 0xffffff);
    lv_obj_set_style_bg_opa(r->tag, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(r->tag, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(r->tag, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(r->tag, 2, LV_PART_MAIN);
    r->sub = row_text(line, &aether_font_20, C_DIM);
    r->where = text(line, &aether_font_20, C_DIM);
}

static void row_paint(trow_t *r, const tr_item_t *it)
{
    if (r->mark != it->mark || r->colour != it->colour) {
        r->mark = it->mark;
        r->colour = it->colour;
        lv_obj_set_hidden(r->marker, r->mark == AIR_MARK_UNKNOWN);
        lv_obj_invalidate(r->marker);
    }
    set_text(r->title, it->title);
    lv_obj_set_style_text_color(r->title, lv_color_hex(it->title_dim ? 0xb3becb : 0xffffff), LV_PART_MAIN);
    set_text(r->tag, SRC_TAG[it->src]);
    lv_obj_set_style_bg_color(r->tag, lv_color_hex(SRC_COLOUR[it->src]), LV_PART_MAIN);
    if (!it->sub[0]) {
        set_text(r->sub, T(MARK_NAME[it->mark]));
    } else if (it->mark == AIR_MARK_UNKNOWN || it->sub_has_model) {
        set_text(r->sub, it->sub);
    } else {
        char sub[sizeof it->sub + 40];
        snprintf(sub, sizeof sub, "%s · %s", T(MARK_NAME[it->mark]), it->sub);
        set_text(r->sub, sub);
    }
    set_text(r->alt, it->alt);
    lv_obj_set_hidden(r->alt, it->alt[0] == '\0');
    lv_obj_set_style_text_color(r->alt, lv_color_hex(it->alt_colour), LV_PART_MAIN);
    set_text(r->where, it->where);
    lv_obj_set_style_text_color(r->where, lv_color_hex(it->where_warn ? C_AMBER : C_DIM), LV_PART_MAIN);
    lv_obj_set_style_border_color(r->row, lv_color_hex(it->alarm ? C_RED : C_EDGE), LV_PART_MAIN);
    lv_obj_set_style_border_width(r->row, it->alarm ? 3 : 1, LV_PART_MAIN);
}

/* Nearest first; then those with a position but no reference; then the rest,
 * most recently heard first. */
static double sort_key(const tr_item_t *it, bool ref, double rlat, double rlon)
{
    if (it->has_pos && ref) {
        return adsb_distance_m(rlat, rlon, it->lat, it->lon);
    }
    if (it->has_pos) {
        return 1e7;
    }
    return 2e7 + (double)it->age_ms;
}

/* The list's empty state: 0 none, 1 nothing listening, 2 listening. */
static int s_empty_kind;
static void empty_show(int kind)
{
    if (kind == s_empty_kind) {
        return;
    }
    if (s_empty) {
        lv_obj_delete(s_empty);
        s_empty = NULL;
    }
    s_empty_kind = kind;
    if (!kind) {
        return;
    }
    s_empty = kind == 1 ? os_empty(s_list, T(T_EMPTY_OFF), T(T_EMPTY_OFF_HINT))
                        : os_empty(s_list, T(T_EMPTY_TITLE), T(T_EMPTY_HINT));
    lv_obj_set_style_pad_top(s_empty, 32, LV_PART_MAIN);
    lv_obj_set_style_text_align(s_empty, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_move_to_index(s_empty, 0);
}

static bool lr_on(void)
{
    return svc_air_lr() != SVC_AIR_LR_OFF;
}

static void gather(bool ref, double rlat, double rlon, uint32_t now)
{
    s_item_n = 0;
    if (rid_on()) {
        s_item_n += traffic_rid_items(s_items + s_item_n, MAX_ITEMS - s_item_n, ref, rlat, rlon, now);
    }
    if (svc_air_lr() == SVC_AIR_LR_ADSB) {
        s_item_n += traffic_adsb_items(s_items + s_item_n, MAX_ITEMS - s_item_n, ref, rlat, rlon, now);
    }
    if (svc_air_lr() == SVC_AIR_LR_FSK || svc_air_lr() == SVC_AIR_LR_FANET) {
        s_item_n += traffic_868_items(s_items + s_item_n, MAX_ITEMS - s_item_n, ref, rlat, rlon, now);
    }
}

static void sync_list(bool ref, double rlat, double rlon)
{
    int reason;
    if (!rid_on() && !lr_on()) {
        reason = 1;
    } else if (s_item_n == 0) {
        reason = 2;
    } else {
        reason = 0;
    }
    empty_show(reason);
    for (size_t i = 0; i < MAX_ITEMS; i++) {
        s_rows[i].live = false;
    }

    static size_t order[MAX_ITEMS];
    static double keyv[MAX_ITEMS];
    for (size_t i = 0; i < s_item_n; i++) {
        order[i] = i;
        keyv[i] = sort_key(&s_items[i], ref, rlat, rlon);
    }
    for (size_t i = 1; i < s_item_n; i++) {
        size_t j = i;
        const size_t v = order[i];
        while (j > 0 && keyv[order[j - 1]] > keyv[v]) {
            order[j] = order[j - 1];
            j--;
        }
        order[j] = v;
    }

    const int32_t keep = lv_obj_get_scroll_y(s_list);
    for (size_t pos = 0; pos < s_item_n; pos++) {
        const tr_item_t *it = &s_items[order[pos]];
        trow_t *r = row_find(it);
        if (!r) {
            for (size_t j = 0; j < MAX_ITEMS; j++) {
                if (!s_rows[j].row) {
                    r = &s_rows[j];
                    break;
                }
            }
            if (!r) {
                continue;
            }
            memset(r, 0, sizeof *r);
            r->src = it->src;
            r->id = it->id;
            snprintf(r->key, sizeof r->key, "%s", it->key);
            row_build(r, s_list);
        }
        r->live = true;
        row_paint(r, it);
        const uint32_t want = (uint32_t)pos + (s_empty ? 1u : 0u);
        if ((uint32_t)lv_obj_get_index(r->row) != want) {
            lv_obj_move_to_index(r->row, (int32_t)want);
        }
    }
    for (size_t i = 0; i < MAX_ITEMS; i++) {
        if (!s_rows[i].row || s_rows[i].live) {
            continue;
        }
        lv_obj_delete(s_rows[i].row);
        memset(&s_rows[i], 0, sizeof s_rows[i]);
    }
    lv_obj_update_layout(s_list);
    lv_obj_scroll_to_y(s_list, keep, LV_ANIM_OFF);
}

/* ------------------------------------------------------------------ radar */

typedef struct {
    const tr_item_t *item;
    lv_point_t point;
    lv_area_t marker, label;
    bool labelled;
} radar_contact_t;

EXT_RAM_BSS_ATTR static radar_contact_t s_radar_contacts[MAX_ITEMS];

static bool radar_overlaps(const lv_area_t *a, const lv_area_t *b)
{
    return a->x1 <= b->x2 && b->x1 <= a->x2 && a->y1 <= b->y2 && b->y1 <= a->y2;
}

static bool radar_label_fits(
    const lv_area_t *label, const lv_area_t *view, const lv_area_t *reserved, size_t reserved_n, size_t count)
{
    if (label->x1 < view->x1 || label->x2 > view->x2 || label->y1 < view->y1 || label->y2 > view->y2) {
        return false;
    }
    for (size_t i = 0; i < reserved_n; i++) {
        if (radar_overlaps(label, &reserved[i])) {
            return false;
        }
    }
    for (size_t i = 0; i < count; i++) {
        const radar_contact_t *c = &s_radar_contacts[i];
        if (radar_overlaps(label, &c->marker) || (c->labelled && radar_overlaps(label, &c->label))) {
            return false;
        }
    }
    return true;
}

static void radar_draw(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target(e);
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    const int32_t w = lv_area_get_width(&a);
    const int32_t h = lv_area_get_height(&a);
    const int32_t cx = a.x1 + w / 2;
    const int32_t cy = a.y1 + h / 2;
    const int32_t R = (w < h ? w : h) / 2 - 24;
    if (R < 40) {
        return;
    }

    double rlat;
    double rlon;
    if (!traffic_reference(&rlat, &rlon)) {
        return;
    }

    lv_draw_arc_dsc_t ring;
    lv_draw_arc_dsc_init(&ring);
    ring.center.x = cx;
    ring.center.y = cy;
    ring.color = lv_color_hex(0x2a3d55);
    ring.width = 2;
    ring.start_angle = 0;
    ring.end_angle = 360;
    lv_draw_label_dsc_t lab;
    lv_draw_label_dsc_init(&lab);
    lab.font = &aether_font_16;
    lab.color = lv_color_hex(0x6b7f96);
    static const double frac[3] = {0.25, 0.5, 1.0};
    lv_area_t reserved[sizeof frac / sizeof *frac + 1];
    size_t reserved_n = 0;
    const int range_km = RANGE_KM[s_range_level];
    for (int i = 0; i < 3; i++) {
        ring.radius = (uint16_t)(R * frac[i]);
        lv_draw_arc(layer, &ring);
        char t[16];
        const double km = range_km * frac[i];
        if (km < 1.0) {
            snprintf(t, sizeof t, "%.0f m", km * 1000.0);
        } else {
            snprintf(t, sizeof t, "%g km", km);
        }
        localise(t);
        lab.text = t;
        lab.text_local = 1;
        lv_point_t label_size;
        lv_text_get_size(&label_size, t, lab.font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        const int32_t y = cy - (int32_t)(R * frac[i]) + 2;
        const lv_area_t la = {cx + 4, y, cx + 4 + label_size.x - 1, y + label_size.y - 1};
        reserved[reserved_n++] = la;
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
    reserved[reserved_n++] = ma;

    const double range_m = range_km * 1000.0;
    const double scale = R / range_m;
    if (svc_air_lr() == SVC_AIR_LR_ADSB) {
        traffic_adsb_trails(layer, cx, cy, scale, rlat, rlon, range_m);
    }

    size_t count = 0;
    for (size_t i = 0; i < s_item_n; i++) {
        const tr_item_t *it = &s_items[i];
        if (!it->has_pos) {
            continue;
        }
        const double d = adsb_distance_m(rlat, rlon, it->lat, it->lon);
        if (d > range_m) {
            continue;
        }
        const double b = adsb_bearing_deg(rlat, rlon, it->lat, it->lon) * M_PI / 180.0;
        const int32_t px = cx + (int32_t)lround(sin(b) * d * scale);
        const int32_t py = cy - (int32_t)lround(cos(b) * d * scale);

        air_mark_draw(layer, px, py, AIR_MARK_SIZE, it->mark,
            it->has_track ? it->track_deg : AIR_MARK_NO_TRACK, it->colour, false);
        const int32_t reach = AIR_MARK_SIZE / 2 + (it->has_track ? 9 : 1);
        s_radar_contacts[count++] = (radar_contact_t){
            .item = it,
            .point = {px, py},
            .marker = {px - reach, py - reach, px + reach, py + reach},
        };
    }

    /* At wide ranges nearby contacts bunch up. Use both sides of a marker
     * before hiding its label, and leave the silhouettes visible. */
    for (size_t i = 0; i < count; i++) {
        radar_contact_t *c = &s_radar_contacts[i];
        const tr_item_t *it = c->item;
        const int32_t px = c->point.x;
        const int32_t py = c->point.y;
        lv_draw_label_dsc_t nl;
        lv_draw_label_dsc_init(&nl);
        nl.font = &aether_font_20;
        nl.color = lv_color_hex(it->colour);
        nl.text = it->radar_name;
        nl.text_local = 1;
        lv_point_t name;
        lv_point_t alt = {0};
        lv_text_get_size(&name, nl.text, nl.font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        if (it->radar_alt[0]) {
            lv_text_get_size(&alt, it->radar_alt, &aether_font_16, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        }
        const int32_t width = LV_MAX(name.x, alt.x);
        const int32_t gap = it->has_track ? 24 : AIR_MARK_SIZE / 2 + 4;
        const int32_t sides[] = {px - gap - width, px + gap};
        const int preferred = px >= cx;
        const int32_t bottom = py + alt.y - 1;
        int32_t lx = sides[preferred];
        lv_area_t label = {lx, py - name.y, lx + width - 1, bottom};
        if (!radar_label_fits(&label, &a, reserved, reserved_n, count)) {
            lx = sides[1 - preferred];
            label.x1 = lx;
            label.x2 = lx + width - 1;
            if (!radar_label_fits(&label, &a, reserved, reserved_n, count)) {
                continue;
            }
        }
        c->label = label;
        c->labelled = true;
        const lv_area_t la = {label.x1, label.y1, label.x2, py - 1};
        lv_draw_label(layer, &nl, &la);
        if (it->radar_alt[0]) {
            nl.text = it->radar_alt;
            nl.font = &aether_font_16;
            nl.color = lv_color_hex(C_DIM);
            const lv_area_t lb = {label.x1, py, label.x2, label.y2};
            lv_draw_label(layer, &nl, &lb);
        }
    }
}

static void range_cb(lv_event_t *e)
{
    const int32_t level = lv_slider_get_value(lv_event_get_target(e));
    if (level == s_range_level) {
        return;
    }
    s_range_level = level;
    lv_label_set_text_fmt(s_range_value, "%d km", RANGE_KM[level]);
    lv_obj_invalidate(s_radar);
}

static void gnss_on_cb(lv_event_t *e)
{
    (void)e;
    /* The person tapped a button that says so: the one place an app may. */
    svc_gnss_set_enabled(true);
    if (!s_gnss_held) {
        svc_gnss_acquire();
        s_gnss_held = true;
    }
    refresh();
}

/* ---------------------------------------------------------------- monitor */

/* Rebuilt when what is listening changes, refreshed in place otherwise. */
static uint32_t s_mon_shape;
static lv_obj_t *s_mon_val[16];
static lv_obj_t *s_mon_recent, *s_mon_since;
enum {
    M_RID,
    M_LR,
    M_FREQ,
    M_ANT,
    M_GPS,
    M_N_RID,
    M_N_ADSB,
    M_N_FLARM,
    M_N_ADSL,
    M_N_FANET,
    M_NOISE,
    M_RANGE,
    M_COUNT
};

static uint32_t mon_shape(void)
{
    return 0x80000000u | (rid_on() ? 1u : 0u) | (uint32_t)svc_air_lr() << 1 |
           (svc_air_lr_available() ? 0x100u : 0u);
}

static lv_obj_t *mon_card(lv_obj_t *parent, const char *caption)
{
    lv_obj_t *c = plain(parent);
    lv_obj_set_size(c, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(c, lv_color_hex(C_CARD), LV_PART_MAIN);
    lv_obj_set_style_radius(c, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_all(c, 18, LV_PART_MAIN);
    lv_obj_set_style_pad_row(c, 12, LV_PART_MAIN);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_t *l = text(c, &aether_font_20, 0xa5b0be);
    lv_label_set_text(l, caption);
    return c;
}

static void mon_row(lv_obj_t *card, int slot, const char *caption)
{
    lv_obj_t *r = plain(card);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_column(r, 16, LV_PART_MAIN);
    lv_obj_t *k = text(r, &aether_font_20, C_DIM);
    lv_label_set_text(k, caption);
    lv_obj_t *v = text(r, &aether_font_20, C_TEXT);
    lv_obj_set_width(v, 0);
    lv_obj_set_flex_grow(v, 1);
    lv_label_set_long_mode(v, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    s_mon_val[slot] = v;
}

static void reset_cb(lv_event_t *e)
{
    (void)e;
    os_haptic_tick();
    svc_air_reset_stats();
    refresh();
}

static void mon_build(void)
{
    lv_obj_clean(s_monitor);
    memset(s_mon_val, 0, sizeof s_mon_val);
    s_mon_recent = s_mon_since = NULL;
    s_mon_shape = mon_shape();
    const svc_air_lr_t lr = svc_air_lr();

    lv_obj_t *c = mon_card(s_monitor, T(T_RECEIVER));
    mon_row(c, M_RID, "Remote ID");
    if (svc_air_lr_available()) {
#if TRAFFIC_HAS_SX1262
        mon_row(c, M_LR, sx1262() ? "SX1262" : "LR2021");
#else
        mon_row(c, M_LR, "LR2021");
#endif
        if (lr != SVC_AIR_LR_OFF) {
            mon_row(c, M_FREQ, T(T_FREQ));
        }
        mon_row(c, M_ANT, T(T_ANTENNA));
    }
    mon_row(c, M_GPS, T(T_GPS));

    if (!rid_on() && lr == SVC_AIR_LR_OFF) {
        return;
    }
    c = mon_card(s_monitor, T(T_RECEIVED));
    if (rid_on()) {
        mon_row(c, M_N_RID, "Remote ID");
    }
    if (lr == SVC_AIR_LR_ADSB) {
        mon_row(c, M_N_ADSB, "ADS-B");
    }
    if (lr == SVC_AIR_LR_FSK) {
        mon_row(c, M_N_FLARM, "FLARM");
        mon_row(c, M_N_ADSL, "ADS-L");
        mon_row(c, M_NOISE, T(T_NOISE));
    }
    if (lr == SVC_AIR_LR_FANET) {
        mon_row(c, M_N_FANET, "FANET");
    }
    if (lr == SVC_AIR_LR_FSK || lr == SVC_AIR_LR_FANET) {
        mon_row(c, M_RANGE, T(T_SIGNAL_RANGE));
    }
    s_mon_since = text(c, &aether_font_16, C_DIM);

    if (lr == SVC_AIR_LR_FSK || lr == SVC_AIR_LR_FANET) {
        c = mon_card(s_monitor, T(T_RECENT));
        s_mon_recent = text(c, &aether_font_20, C_TEXT);
        lv_obj_set_width(s_mon_recent, LV_PCT(100));
        lv_label_set_long_mode(s_mon_recent, LV_LABEL_LONG_MODE_WRAP);
    }
    if (lr != SVC_AIR_LR_OFF) {
        lv_obj_t *b = lv_button_create(s_monitor);
        lv_obj_set_size(b, LV_PCT(100), OS_ROW_MIN);
        lv_obj_add_event_cb(b, reset_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, T(T_RESET));
        lv_obj_center(l);
    }
}

static void mon_set(int slot, const char *s)
{
    if (s_mon_val[slot]) {
        set_text(s_mon_val[slot], s);
    }
}

static void mon_refresh(void)
{
    if (!s_monitor || lv_obj_is_hidden(s_monitor)) {
        return;
    }
    if (mon_shape() != s_mon_shape) {
        mon_build();
    }
    char buf[96];
    const svc_air_lr_t lr = svc_air_lr();
    const svc_air_state_t st = svc_air_lr_state();
    mon_set(M_RID, T(rid_on() ? T_STATE_ON : T_STATE_OFF));
    if (lr == SVC_AIR_LR_OFF) {
        snprintf(buf, sizeof buf, "%s", T(T_NOTHING));
    } else {
        snprintf(buf, sizeof buf, "%s \xC2\xB7 %s", lr_name(lr),
            T(st == SVC_AIR_BUSY ? T_STATE_PAUSED : T_STATE_ON));
    }
    mon_set(M_LR, buf);
    snprintf(buf, sizeof buf, "%.1f MHz", svc_air_lr_hz(lr) / 1e6);
    localise(buf);
    mon_set(M_FREQ, buf);
    mon_set(M_ANT, T(board_lora_antenna() == BOARD_ANT_EXTERNAL ? T_ANT_EXT : T_ANT_INT));
    double rlat;
    double rlon;
    mon_set(M_GPS, T(traffic_reference(&rlat, &rlon) ? T_GPS_FIX : T_GPS_NOFIX));

    svc_air_stats_t s;
    svc_air_stats(&s);
    snprintf(buf, sizeof buf, T(T_RID_FMT), (unsigned)svc_scan_aircraft()->n);
    mon_set(M_N_RID, buf);
    snprintf(buf, sizeof buf, T(T_ADSB_FMT), (unsigned long)s.adsb_frames, (unsigned long)s.adsb_per_min);
    mon_set(M_N_ADSB, buf);
    static const int SLOT[SVC_AIR_PROTO_COUNT] = {M_N_FLARM, M_N_ADSL, M_N_FANET};
    for (int k = 0; k < SVC_AIR_PROTO_COUNT; k++) {
        snprintf(buf, sizeof buf, T(T_GOOD_FMT), (unsigned long)s.proto[k].good,
            (unsigned long)s.proto[k].bad, (unsigned long)s.proto[k].per_min);
        mon_set(SLOT[k], buf);
    }
    snprintf(buf, sizeof buf, "%lu", (unsigned long)s.noise);
    mon_set(M_NOISE, buf);
    if (s.has_rssi) {
        snprintf(buf, sizeof buf, "%.0f \xE2\x80\xA6 %.0f dBm", s.rssi_min_x2 / 2.0, s.rssi_max_x2 / 2.0);
        mon_set(M_RANGE, buf);
    } else {
        mon_set(M_RANGE, "\xE2\x80\x94");
    }
    if (s_mon_since) {
        snprintf(buf, sizeof buf, T(T_SINCE_FMT), (unsigned long)((svc_air_now_ms() - s.since_ms) / 60000u));
        set_text(s_mon_since, lr != SVC_AIR_LR_OFF ? buf : "");
        lv_obj_set_hidden(s_mon_since, lr == SVC_AIR_LR_OFF);
    }
    if (s_mon_recent) {
        static const char *const NAME[SVC_AIR_PROTO_COUNT] = {"FLARM", "ADS-L", "FANET"};
        svc_air_frame_t f[SVC_AIR_RECENT];
        const size_t n = svc_air_recent(f, SVC_AIR_RECENT);
        char lines[SVC_AIR_RECENT * 72];
        size_t k = 0;
        lines[0] = '\0';
        const uint32_t now = svc_air_now_ms();
        for (size_t i = 0; i < n && k < sizeof lines; i++) {
            char ago[24];
            snprintf(ago, sizeof ago, T(T_AGO_FMT), (unsigned long)((now - f[i].t_ms) / 1000u));
            k += (size_t)snprintf(lines + k, sizeof lines - k, "%s%s \xC2\xB7 %s %06lX \xC2\xB7 %.0f dBm%s%s",
                i ? "\n" : "", ago, NAME[f[i].proto], (unsigned long)f[i].addr, f[i].rssi_x2 / 2.0,
                f[i].good ? "" : " \xC2\xB7 ", f[i].good ? "" : T(T_BAD_CRC));
        }
        set_text(s_mon_recent, n ? lines : T(T_NONE_YET));
        lv_obj_set_style_text_color(s_mon_recent, lv_color_hex(n ? C_TEXT : C_DIM), LV_PART_MAIN);
    }
}

/* ----------------------------------------------------------- the header */

static void tab_show(void)
{
    for (int i = 0; i < 3; i++) {
        chip_paint(s_tab[i], i == s_tab_on || (s_wide && i == TAB_LIST && s_tab_on == TAB_RADAR));
    }
    const bool mon = s_tab_on == TAB_MONITOR;
    lv_obj_set_hidden(s_monitor, !mon);
    if (s_wide) {
        lv_obj_set_hidden(s_list, mon);
        lv_obj_set_hidden(s_radar_box, mon);
    } else {
        lv_obj_set_hidden(s_list, s_tab_on != TAB_LIST);
        lv_obj_set_hidden(s_radar_box, s_tab_on != TAB_RADAR);
    }
    mon_refresh();
}

static void tab_cb(lv_event_t *e)
{
    s_tab_on = (int)(intptr_t)lv_event_get_user_data(e);
    tab_show();
}

static void refresh(void)
{
    if (!s_root) {
        return;
    }
    const uint32_t now = (uint32_t)lv_tick_get();
    double rlat = 0;
    double rlon = 0;
    const bool ref = traffic_reference(&rlat, &rlon);
    gather(ref, rlat, rlon, now);

    size_t located = 0;
    for (size_t i = 0; i < s_item_n; i++) {
        if (s_items[i].has_pos) {
            located++;
        }
    }
    char buf[160];
    snprintf(buf, sizeof buf, "%s %u \xC2\xB7 %s %u", T(T_AIRCRAFT), (unsigned)s_item_n, T(T_WITH_POS),
        (unsigned)located);
    set_text(s_inline, buf);

    /* The button names what is listening: Remote ID, the LR2021's choice, both, or nothing. */
    const bool any = rid_on() || lr_on();
    /* Both at once in the protocols' own short names: the header has room
     * for about twenty characters beside the title, in every language. */
    if (rid_on() && lr_on()) {
        snprintf(buf, sizeof buf, "RID + %s  " LV_SYMBOL_DOWN,
            svc_air_lr() == SVC_AIR_LR_FSK ? "FLARM\xC2\xB7"
                                             "ADS-L"
                                           : lr_name(svc_air_lr()));
    } else if (any) {
        snprintf(buf, sizeof buf, "%s  " LV_SYMBOL_DOWN, rid_on() ? "Remote ID" : lr_name(svc_air_lr()));
    } else {
        snprintf(buf, sizeof buf, "%s  " LV_SYMBOL_DOWN, T(T_SOURCES));
    }
    set_text(s_src_label, buf);
    lv_obj_set_style_bg_color(s_src, lv_color_hex(any ? C_ACCENT : 0x30363d), LV_PART_MAIN);

    const bool busy = svc_air_lr_state() == SVC_AIR_BUSY;
    set_text(s_note, busy ? T_LR(T_NOTE_BUSY, S_NOTE_BUSY) : "");
    lv_obj_set_hidden(s_note, !busy);
    lv_obj_set_style_text_color(s_note, lv_color_hex(C_AMBER), LV_PART_MAIN);

    sync_list(ref, rlat, rlon);
    if (s_radar_note) {
        lv_obj_set_hidden(s_radar_note, ref);
        lv_obj_set_hidden(s_radar, !ref);
        const bool enabled = svc_gnss_enabled();
        lv_obj_set_hidden(s_gnss_on, enabled);
        set_text(s_radar_hint, T(enabled ? T_WAIT_REF : T_NO_REF));
    }
    if (s_radar) {
        lv_obj_invalidate(s_radar);
    }
    mon_refresh();
}

static void tick_cb(lv_timer_t *t)
{
    (void)t;
    refresh();
    sheet_paint();
}

/* ----------------------------------------------------------------- build */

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
    lv_obj_t *nt = s_radar_hint = text(s_radar_note, &aether_font_26, C_DIM);
    lv_obj_set_width(nt, LV_PCT(90));
    lv_label_set_long_mode(nt, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(nt, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_label_set_text(nt, T(T_NO_REF));
    s_gnss_on = lv_button_create(s_radar_note);
    lv_obj_set_size(s_gnss_on, LV_PCT(80), OS_ROW_MIN);
    lv_obj_add_event_cb(s_gnss_on, gnss_on_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(s_gnss_on);
    lv_label_set_text(l, T(T_GNSS_ON));
    lv_obj_center(l);

    lv_obj_t *range = plain(s_radar_box);
    lv_obj_set_size(range, LV_PCT(100), OS_ROW_MIN);
    const int32_t last = (int32_t)(sizeof RANGE_KM / sizeof RANGE_KM[0]) - 1;
    lv_obj_t *min = text(range, &aether_font_16, C_DIM);
    lv_obj_t *max = text(range, &aether_font_16, C_DIM);
    lv_label_set_text_fmt(min, "%d km", RANGE_KM[0]);
    lv_label_set_text_fmt(max, "%d km", RANGE_KM[last]);
    lv_obj_align(min, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_align(max, LV_ALIGN_RIGHT_MID, 0, 0);
    s_range_value = text(range, &aether_font_20, C_TEXT);
    lv_label_set_text_fmt(s_range_value, "%d km", RANGE_KM[s_range_level]);
    lv_obj_align(s_range_value, LV_ALIGN_TOP_MID, 0, 0);

    lv_obj_t *slider = lv_slider_create(range);
    lv_obj_set_size(slider, LV_PCT(70), 12);
    lv_obj_center(slider);
    os_touch_reach(slider, OS_TOUCH_FLOOR, 12);
    lv_obj_set_style_bg_color(slider, lv_color_hex(C_EDGE), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(slider, lv_color_hex(C_ACCENT), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(slider, lv_color_hex(C_ACCENT), LV_PART_KNOB);
    lv_slider_set_range(slider, 0, last);
    lv_slider_set_value(slider, s_range_level, LV_ANIM_OFF);
    lv_obj_add_event_cb(slider, range_cb, LV_EVENT_VALUE_CHANGED, NULL);
}

static void build_face(lv_obj_t *root)
{
    s_wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, s_wide ? 12 : 16, LV_PART_MAIN);
    if (s_wide && s_tab_on == TAB_RADAR) {
        s_tab_on = TAB_LIST;
    }

    /* Title and what is listening; on its side, the tabs and the counters too. */
    s_header = plain(root);
    lv_obj_set_size(s_header, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_header, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_header, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_header, OS_CHIP_GAP, LV_PART_MAIN);
    lv_obj_t *title = text(s_header, &aether_font_32, C_TEXT);
    lv_label_set_text(title, T(T_NAME));

    lv_obj_t *tabs = s_header;
    if (!s_wide) {
        lv_obj_t *grow = plain(s_header);
        lv_obj_set_size(grow, 0, 1);
        lv_obj_set_flex_grow(grow, 1);
    }
    s_src = chip(s_header, "", sheet_open, NULL);
    s_src_label = lv_obj_get_child(s_src, 0);
    if (s_wide) {
        /* ONE ROW: the counters give way, cut with an ellipsis; the chips keep
         * their size. */
        s_inline = text(s_header, &aether_font_20, C_DIM);
        lv_obj_set_width(s_inline, 0);
        lv_obj_set_flex_grow(s_inline, 1);
        lv_label_set_long_mode(s_inline, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_height(s_inline, lv_font_get_line_height(&aether_font_20));
        lv_obj_move_to_index(s_inline, 1);
        s_note = text(root, &aether_font_20, C_AMBER);
    } else {
        s_inline = text(root, &aether_font_20, C_DIM);
        lv_obj_set_width(s_inline, LV_PCT(100));
        lv_label_set_long_mode(s_inline, LV_LABEL_LONG_MODE_WRAP);
        s_note = text(root, &aether_font_20, C_AMBER);
        lv_obj_set_width(s_note, LV_PCT(100));
        lv_label_set_long_mode(s_note, LV_LABEL_LONG_MODE_WRAP);
        tabs = plain(root);
        lv_obj_set_size(tabs, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(tabs, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(tabs, OS_CHIP_GAP, LV_PART_MAIN);
    }
    memset(s_tab, 0, sizeof s_tab);
    if (s_wide) {
        s_tab[TAB_LIST] = chip(tabs, T(T_TRAFFIC), tab_cb, (void *)(intptr_t)TAB_LIST);
        s_tab[TAB_MONITOR] = chip(tabs, T(T_MONITOR), tab_cb, (void *)(intptr_t)TAB_MONITOR);
        lv_obj_move_to_index(s_tab[TAB_LIST], 2);
        lv_obj_move_to_index(s_tab[TAB_MONITOR], 3);
    } else {
        s_tab[TAB_LIST] = chip(tabs, T(T_LIST), tab_cb, (void *)(intptr_t)TAB_LIST);
        s_tab[TAB_RADAR] = chip(tabs, T(T_RADAR), tab_cb, (void *)(intptr_t)TAB_RADAR);
        s_tab[TAB_MONITOR] = chip(tabs, T(T_MONITOR), tab_cb, (void *)(intptr_t)TAB_MONITOR);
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

    s_monitor = lv_obj_create(s_body);
    lv_obj_set_size(s_monitor, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_opa(s_monitor, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_monitor, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_monitor, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_monitor, 16, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_monitor, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(s_monitor, LV_DIR_VER);
    os_corner_list_end(s_monitor, 0);
    s_mon_shape = 0;

    if (s_wide) {
        lv_obj_set_size(s_radar_box, LV_PCT(44), LV_PCT(100));
        lv_obj_set_size(s_list, 0, LV_PCT(100));
        lv_obj_set_flex_grow(s_list, 1);
    } else {
        lv_obj_set_size(s_radar_box, LV_PCT(100), LV_PCT(100));
        lv_obj_set_size(s_list, LV_PCT(100), LV_PCT(100));
    }

    memset(s_rows, 0, sizeof s_rows);
    s_empty = NULL;
    s_empty_kind = 0;
    tab_show();
    refresh();
}

static void face_reset(void)
{
    memset(s_rows, 0, sizeof s_rows);
    memset(s_tab, 0, sizeof s_tab);
    memset(s_mon_val, 0, sizeof s_mon_val);
    s_header = s_body = s_list = s_radar_box = s_radar = s_monitor = NULL;
    s_inline = s_note = s_src = s_src_label = NULL;
    s_range_value = s_radar_note = s_empty = NULL;
    s_radar_hint = s_gnss_on = NULL;
    s_mon_recent = s_mon_since = NULL;
    s_empty_kind = 0;
}

static void on_resize(lv_event_t *e)
{
    (void)e;
    const bool wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    if (wide == s_wide || !s_root) {
        return;
    }
    lv_obj_clean(s_root);
    face_reset();
    build_face(s_root);
}

static void on_create(lv_obj_t *root)
{
    /* Watched: the screen stays on while it is open. */
    os_power_wake_lock();
    s_root = root;
    if (svc_gnss_enabled()) {
        svc_gnss_acquire();
        s_gnss_held = true;
    }
    build_face(root);
    lv_obj_add_event_cb(root, on_resize, LV_EVENT_SIZE_CHANGED, NULL);
    if (s_tick) {
        lv_timer_delete(s_tick);
    }
    s_tick = lv_timer_create(tick_cb, 1000, NULL);
}

static void on_destroy(void)
{
    os_power_wake_unlock();
    if (s_tick) {
        lv_timer_delete(s_tick);
        s_tick = NULL;
    }
    if (s_gnss_held) {
        svc_gnss_release();
        s_gnss_held = false;
    }
    if (os_modal_is_open()) {
        os_modal_close();
    }
    traffic_rid_detail_destroy();
    traffic_adsb_detail_destroy();
    traffic_868_detail_destroy();
    face_reset();
    s_root = NULL;
}

static void on_resume(void)
{
    refresh();
}

static const os_app_t TRAFFIC_APP = {
    .id = TRAFFIC_APP_ID,
    .name = traffic_name,
    .icon = AETHER_SYM_ADSB,
    .color = 0x0a84ff,
    .wants_gps = true,
    .notifies = true,
    .on_create = on_create,
    .on_destroy = on_destroy,
    .on_resume = on_resume,
};

void app_traffic_register(void)
{
    os_app_register(&TRAFFIC_APP);
    traffic_rid_register();
    traffic_adsb_register();
    /* The 868 table keeps up while neither this app nor the map is open. */
    os_core_add_tick(svc_air_tick, "air");
    traffic_868_register();   /* the map card's way back to an 868 MHz aircraft */
    /* Remote ID's drone alerts were their own app's: a mute set there stays set. */
    if (os_notify_app_muted("remoteid")) {
        os_notify_set_app_muted(TRAFFIC_APP_ID, true);
        os_notify_set_app_muted("remoteid", false);
    }
}
