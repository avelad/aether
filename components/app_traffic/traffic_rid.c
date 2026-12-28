/*
 * The Remote ID side of Air traffic: the drones broadcasting around you.
 *
 * ASTM F3411 obliges an aircraft to say who and where it is, in the clear, to
 * anyone listening. The detail shows what it said, in the six groups the
 * standard splits it into, and nothing it did not say: an absent field reads
 * as absent rather than as zero, because 0,0 is a real place in the Atlantic.
 *
 * Aircraft are keyed by UAS ID, not by transmitter address (rid_table.h). They
 * are also deliberately absent from app_ble: a drone 60 m up is not a gadget in
 * a Bluetooth list, and the same advertisement must not be counted twice.
 */
#include "traffic_internal.h"

#include <stdio.h>
#include <string.h>

#include "lvgl.h"

#include "aether_font.h"
#include "app_maps.h"
#include "os_core.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_notify.h"
#include "os_metrics.h"
#include "os_fmt.h"
#include "os_palette.h"
#include "rid_table.h"
#include "svc_scan.h"
#include "adsb.h"
#include <math.h>

/* ------------------------------------------------------------------ i18n */

#include "app_traffic_i18n_R.inc"

static const char *T(int id)
{
    const char *s = R_STR[os_i18n_lang()][id];
    return s ? s : R_STR[OS_LANG_EN][id];
}

/* Render an ODID enum, refusing to invent a value it does not have. Every one
 * of these arrives from a stranger's transmitter, so a value outside the
 * standard is possible and must read as unknown rather than index off the end
 * of the table. */
static const char *enum_str(int base, int count, int v)
{
    if (v < 0 || v >= count) {
        return T(T_UNKNOWN);
    }
    return T(base + v);
}
static const char *ua_type_str(int v)
{
    /* Generated keys are sorted as strings, so T_UA_10 follows T_UA_1. */
    static const int ids[] = {
        T_UA_0,
        T_UA_1,
        T_UA_2,
        T_UA_3,
        T_UA_4,
        T_UA_5,
        T_UA_6,
        T_UA_7,
        T_UA_8,
        T_UA_9,
        T_UA_10,
        T_UA_11,
        T_UA_12,
        T_UA_13,
        T_UA_14,
        T_UA_15,
    };
    return T(v >= 0 && (size_t)v < sizeof ids / sizeof *ids ? ids[v] : T_UNKNOWN);
}

static const char *id_type_str(int v)
{
    return enum_str(T_IDT_0, 5, v);
}
static const char *status_str(int v)
{
    return enum_str(T_ST_0, 5, v);
}
static const char *height_ref_str(int v)
{
    return enum_str(T_HR_0, 2, v);
}
static const char *category_str(int v)
{
    return enum_str(T_CAT_0, 4, v);
}
static const char *desc_type_str(int v)
{
    return enum_str(T_DT_0, 3, v);
}
static const char *op_loc_str(int v)
{
    return enum_str(T_OL_0, 3, v);
}

/* ----------------------------------------------------------------- state */

static char s_detail_id[ODID_ID_SIZE + 1];
static bool s_map_origin;
static bool detail_back(void)
{
    return s_map_origin && app_maps_return();
}
static void return_map_cb(lv_event_t *e)
{
    (void)e;
    detail_back();
}

/* A coordinate with the language's own decimal mark. */
static void fmt_coord(char *out, size_t cap, double v)
{
    os_fmt_num(out, cap, v, 6, 6);
}

static void fmt_1dp(char *out, size_t cap, double v, const char *unit)
{
    os_fmt_unit(out, cap, v, 1, unit);
}

/* The accuracy enums are ranges, not numbers, and the standard's ladder is not
 * uniform. Rendering them from a table keeps "< 3 m" out of the translations —
 * a metre is a metre in all six languages. */
static const char *horiz_acc_str(int v)
{
    static const char *const M[] = {"", "< 18,5 km", "< 7,4 km", "< 3,7 km", "< 1,85 km", "< 926 m",
        "< 555 m", "< 185 m", "< 92 m", "< 30 m", "< 10 m", "< 3 m", "< 1 m"};
    return (v > 0 && v < 13) ? M[v] : "—";
}
static const char *vert_acc_str(int v)
{
    static const char *const M[] = {"", "< 150 m", "< 45 m", "< 25 m", "< 10 m", "< 3 m", "< 1 m"};
    return (v > 0 && v < 7) ? M[v] : "—";
}
static const char *speed_acc_str(int v)
{
    static const char *const M[] = {"", "< 10 m/s", "< 3 m/s", "< 1 m/s", "< 0,3 m/s"};
    return (v > 0 && v < 5) ? M[v] : "—";
}
static const char *time_acc_str(int v)
{
    static char b[16];
    if (v <= 0 || v > 15) {
        return "—";
    }
    snprintf(b, sizeof b, "< %d%c%d s", v / 10, os_fmt_mark(), v % 10);
    return b;
}

/* ---------------------------------------------------------- small pieces */

static lv_obj_t *plain(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(o, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(o, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(o, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(o, false);
    /* lv_obj_create hands out CLICKABLE by default, and a clickable child eats
     * the press its parent wanted. app_ble lost most of its taps to this. */
    lv_obj_set_clickable(o, false);
    return o;
}

/* Cards keep their own caption and a two-column grid of labelled values. */
static const int32_t s_field_cols[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
static const int32_t s_field_rows[] = {LV_GRID_CONTENT, LV_GRID_CONTENT, LV_GRID_CONTENT, LV_GRID_CONTENT,
    LV_GRID_CONTENT, LV_GRID_CONTENT, LV_GRID_CONTENT, LV_GRID_CONTENT, LV_GRID_TEMPLATE_LAST};
static unsigned s_field_slot;
static bool s_field_position;

static lv_obj_t *group(lv_obj_t *parent, const char *title)
{
    lv_obj_t *card = plain(parent);
    lv_obj_set_width(card, LV_PCT(100));
    lv_obj_set_height(card, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(card, lv_color_hex(OS_C_CARD), LV_PART_MAIN);
    lv_obj_set_style_radius(card, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_all(card, 18, LV_PART_MAIN);
    lv_obj_set_style_pad_row(card, 18, LV_PART_MAIN);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);

    lv_obj_t *caption = lv_label_create(card);
    lv_label_set_text(caption, title);
    lv_obj_set_width(caption, LV_PCT(100));
    lv_obj_set_style_text_font(caption, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(caption, lv_color_hex(OS_C_DIM), LV_PART_MAIN);
    lv_label_set_long_mode(caption, LV_LABEL_LONG_MODE_WRAP);

    lv_obj_t *fields = plain(card);
    lv_obj_set_width(fields, LV_PCT(100));
    lv_obj_set_height(fields, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_column(fields, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_row(fields, 20, LV_PART_MAIN);
    lv_obj_set_grid_dsc_array(fields, s_field_cols, s_field_rows);
    s_field_slot = 0;
    s_field_position = title == T(T_G_POS);
    return fields;
}

static bool field_full_width(int key)
{
    switch (key) {
    case T_STATUS:
    case T_LAT:
    case T_LON:
    case T_DESC_TYPE:
    case T_DESC:
    case T_OP_ID:
    case T_OP_LOC:
    case T_OP_LAT:
    case T_OP_LON:
    case T_TECHS_SEEN:
        return true;
    default:
        return false;
    }
}

static lv_obj_t *kv(lv_obj_t *parent, int key, const char *value, uint32_t color)
{
    bool full = field_full_width(key);
    if (full && (s_field_slot & 1)) {
        s_field_slot++;
    }
    lv_obj_t *field = plain(parent);
    lv_obj_set_height(field, LV_SIZE_CONTENT);
    lv_obj_set_grid_cell(field, LV_GRID_ALIGN_STRETCH, full ? 0 : s_field_slot % 2, full ? 2 : 1,
        LV_GRID_ALIGN_START, s_field_slot / 2, 1);
    s_field_slot += full ? 2 : 1;
    lv_obj_set_style_pad_row(field, 6, LV_PART_MAIN);
    lv_obj_set_flex_flow(field, LV_FLEX_FLOW_COLUMN);

    lv_obj_t *label = lv_label_create(field);
    lv_label_set_text(label, T(key));
    lv_obj_set_width(label, LV_PCT(100));
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(label, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, lv_color_hex(OS_C_DIM), LV_PART_MAIN);

    lv_obj_t *vl = lv_label_create(field);
    lv_label_set_text(vl, value);
    lv_obj_set_width(vl, LV_PCT(100));
    lv_obj_set_style_text_font(vl, s_field_position ? &aether_font_32 : &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_color(vl, lv_color_hex(color), LV_PART_MAIN);
    lv_label_set_long_mode(vl, LV_LABEL_LONG_MODE_WRAP);
    return vl;
}

static void note(lv_obj_t *parent, const char *text, uint32_t bg, uint32_t fg)
{
    lv_obj_t *n = lv_obj_create(parent);
    lv_obj_set_width(n, LV_PCT(100));
    lv_obj_set_height(n, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(n, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_border_width(n, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(n, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_all(n, 12, LV_PART_MAIN);
    lv_obj_set_scrollable(n, false);
    lv_obj_t *l = lv_label_create(n);
    lv_label_set_text(l, text);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_color(l, lv_color_hex(fg), LV_PART_MAIN);
}

/* --------------------------------------------------------------- detail */

static lv_obj_t *s_detail_root, *s_detail_columns, *s_detail_left, *s_detail_right;
static bool s_detail_wide;
/* Reflow existing cards on rotation; only the root owns scrolling. */
static void detail_layout(void)
{
    if (!s_detail_columns) {
        return;
    }
    s_detail_wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    lv_obj_set_flex_flow(s_detail_columns, s_detail_wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(s_detail_left, LV_PCT(s_detail_wide ? 48 : 100));
    lv_obj_set_width(s_detail_right, LV_PCT(s_detail_wide ? 48 : 100));
}

static void detail_resize(lv_event_t *event)
{
    LV_UNUSED(event);
    int32_t keep = lv_obj_get_scroll_y(s_detail_root);
    detail_layout();
    lv_obj_update_layout(s_detail_root);
    lv_obj_scroll_to_y(s_detail_root, keep, LV_ANIM_OFF);
}

static void detail_build(lv_obj_t *root);
static const rid_aircraft_t *detail_find(void);
static uint16_t detail_shape(const rid_aircraft_t *a);

static double s_map_lat, s_map_lon;

/* Render through the same formatting path on creation and refresh. Only
 * changed label text is replaced; widgets survive ordinary telemetry updates. */
static lv_obj_t *s_detail_values[48], *s_detail_title, *s_detail_sub;
static size_t s_detail_value_n;
static bool s_detail_updating;
static bool s_detail_has_addr;
static uint8_t s_detail_addr[6];
static lv_timer_t *s_detail_tick;
static uint16_t s_detail_shape;

static void detail_text(lv_obj_t *label, const char *text)
{
    if (strcmp(lv_label_get_text(label), text) != 0) {
        lv_label_set_text(label, text);
    }
}

static lv_obj_t *detail_group(lv_obj_t *parent, const char *title)
{
    return s_detail_updating ? parent : group(parent, title);
}

static lv_obj_t *detail_kv(lv_obj_t *parent, int key, const char *value, uint32_t color)
{
    LV_ASSERT(s_detail_value_n < sizeof s_detail_values / sizeof s_detail_values[0]);
    lv_obj_t *label;
    if (s_detail_updating) {
        label = s_detail_values[s_detail_value_n];
        detail_text(label, value);
        lv_obj_set_style_text_color(label, lv_color_hex(color), LV_PART_MAIN);
    } else {
        label = kv(parent, key, value, color);
        s_detail_values[s_detail_value_n] = label;
    }
    s_detail_value_n++;
    return label;
}

static void map_open(lv_event_t *ev)
{
    LV_UNUSED(ev);
    os_haptic_tick();
    app_maps_focus(s_map_lat, s_map_lon, s_detail_id);
    os_app_open("maps");
}

static void columns_build(lv_obj_t *root)
{
    if (!s_detail_updating) {
        s_detail_columns = plain(root);
        lv_obj_set_width(s_detail_columns, LV_PCT(100));
        lv_obj_set_height(s_detail_columns, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_row(s_detail_columns, 18, LV_PART_MAIN);
        lv_obj_set_flex_align(
            s_detail_columns, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
        s_detail_left = plain(s_detail_columns);
        s_detail_right = plain(s_detail_columns);
        lv_obj_t *columns[] = {s_detail_left, s_detail_right};
        for (size_t i = 0; i < 2; i++) {
            lv_obj_set_height(columns[i], LV_SIZE_CONTENT);
            lv_obj_set_flex_flow(columns[i], LV_FLEX_FLOW_COLUMN);
            lv_obj_set_style_pad_row(columns[i], 18, LV_PART_MAIN);
        }
        detail_layout();
    }
}

/* Position and movement, then its accuracy. */
static void position_groups(const ODID_UAS_Data *o)
{
    char buf[96];
    lv_obj_t *g;
    if (o->LocationValid) {
        g = detail_group(s_detail_left, T(T_G_POS));
        uint32_t color;
        if (o->Location.Status == ODID_STATUS_AIRBORNE) {
            color = OS_C_GOOD;
        } else if (o->Location.Status == ODID_STATUS_EMERGENCY) {
            color = OS_C_BAD;
        } else {
            color = OS_C_TEXT;
        }
        detail_kv(g, T_STATUS, status_str(o->Location.Status), color);
        fmt_coord(buf, sizeof buf, o->Location.Latitude);
        detail_kv(g, T_LAT, buf, OS_C_TEXT);
        fmt_coord(buf, sizeof buf, o->Location.Longitude);
        detail_kv(g, T_LON, buf, OS_C_TEXT);
        fmt_1dp(buf, sizeof buf, o->Location.AltitudeBaro, "m");
        detail_kv(g, T_ALT_BARO, buf, OS_C_TEXT);
        fmt_1dp(buf, sizeof buf, o->Location.AltitudeGeo, "m");
        detail_kv(g, T_ALT_GEO, buf, OS_C_TEXT);
        fmt_1dp(buf, sizeof buf, o->Location.Height, "m");
        detail_kv(g, T_HEIGHT, buf, OS_C_TEXT);
        detail_kv(g, T_HEIGHT_REF, height_ref_str(o->Location.HeightType), OS_C_TEXT);
        fmt_1dp(buf, sizeof buf, o->Location.SpeedHorizontal, "m/s");
        detail_kv(g, T_SPEED_H, buf, OS_C_TEXT);
        fmt_1dp(buf, sizeof buf, o->Location.SpeedVertical, "m/s");
        detail_kv(g, T_SPEED_V, buf, OS_C_TEXT);
        snprintf(buf, sizeof buf, "%d°", (int)(o->Location.Direction + 0.5f));
        detail_kv(g, T_DIRECTION, buf, OS_C_TEXT);

        /* --- accuracy --- */
        g = detail_group(s_detail_left, T(T_G_ACC));
        detail_kv(g, T_ACC_H, horiz_acc_str(o->Location.HorizAccuracy), OS_C_TEXT);
        detail_kv(g, T_ACC_V, vert_acc_str(o->Location.VertAccuracy), OS_C_TEXT);
        detail_kv(g, T_ACC_BARO, vert_acc_str(o->Location.BaroAccuracy), OS_C_TEXT);
        detail_kv(g, T_ACC_SPEED, speed_acc_str(o->Location.SpeedAccuracy), OS_C_TEXT);
        detail_kv(g, T_ACC_TIME, time_acc_str(o->Location.TSAccuracy), OS_C_TEXT);
    }
}

static void operator_group(const ODID_UAS_Data *o)
{
    char buf[96];
    lv_obj_t *g;
    if (o->OperatorIDValid || o->SystemValid) {
        g = detail_group(s_detail_right, T(T_G_OPERATOR));
        if (o->OperatorIDValid) {
            detail_kv(g, T_OP_ID, o->OperatorID.OperatorId, OS_C_TEXT);
        }
        if (o->SystemValid) {
            detail_kv(g, T_OP_LOC, op_loc_str(o->System.OperatorLocationType), OS_C_TEXT);
            fmt_coord(buf, sizeof buf, o->System.OperatorLatitude);
            detail_kv(g, T_OP_LAT, buf, OS_C_TEXT);
            fmt_coord(buf, sizeof buf, o->System.OperatorLongitude);
            detail_kv(g, T_OP_LON, buf, OS_C_TEXT);
            fmt_1dp(buf, sizeof buf, o->System.OperatorAltitudeGeo, "m");
            detail_kv(g, T_OP_ALT, buf, OS_C_TEXT);
            if (o->System.AreaCount > 1) {
                snprintf(buf, sizeof buf, "%u", (unsigned)o->System.AreaCount);
                detail_kv(g, T_OP_AREA, buf, OS_C_TEXT);
            } else {
                detail_kv(g, T_OP_AREA, T(T_UNDECLARED), OS_C_FAINT);
            }
        }
    }
}

/* Reception: what we know because we heard it, not because it said so. */
static void reception_group(const rid_aircraft_t *a)
{
    char buf[96];
    lv_obj_t *g;
    g = detail_group(s_detail_right, T(T_G_RX));
    buf[0] = '\0';
    for (int i = 0; i < ODID_TECH_COUNT; i++) {
        if (!(a->tech_seen & (1u << i))) {
            continue;
        }
        if (buf[0]) {
            strncat(buf, ", ", sizeof buf - strlen(buf) - 1);
        }
        strncat(buf, odid_tech_name((odid_tech_t)i), sizeof buf - strlen(buf) - 1);
    }
    detail_kv(g, T_TECHS_SEEN, buf[0] ? buf : T(T_UNKNOWN), OS_C_TEXT);
    if (a->channel) {
        snprintf(buf, sizeof buf, "%u", (unsigned)a->channel);
        detail_kv(g, T_CHANNEL, buf, OS_C_TEXT);
    }
    snprintf(buf, sizeof buf, "%lu", (unsigned long)a->msg_count);
    detail_kv(g, T_MSGS, buf, OS_C_TEXT);
    os_fmt_ago(buf, sizeof buf, (uint32_t)(lv_tick_get() - a->last_seen_ms) / 1000u);
    detail_kv(g, T_SEEN, buf, OS_C_DIM);
}

static void map_button(lv_obj_t *root, const rid_aircraft_t *a, const ODID_UAS_Data *o)
{
    if (rid_has_position(a)) {
        s_map_lat = o->Location.Latitude;
        s_map_lon = o->Location.Longitude;
        /* Opened from the map's card, "Back to map" at the top is already
         * the way there: a second map button would be the same place twice. */
        if (!s_detail_updating && !(s_map_origin && app_maps_has_return())) {
            lv_obj_t *b = lv_button_create(root);
            lv_obj_set_width(b, LV_PCT(100));
            lv_obj_set_height(b, 50);
            lv_obj_set_style_bg_color(b, lv_color_hex(OS_C_BLUE_DIM), LV_PART_MAIN);
            lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
            lv_obj_add_event_cb(b, map_open, LV_EVENT_CLICKED, NULL);
            lv_obj_t *bl = lv_label_create(b);
            lv_label_set_text(bl, T(T_VIEW_MAP));
            lv_obj_set_style_text_color(bl, lv_color_hex(OS_C_LINK), LV_PART_MAIN);
            lv_obj_center(bl);
        }
    }
}

static void detail_build(lv_obj_t *root)
{
    s_detail_value_n = 0;
    if (!s_detail_updating) {
        lv_obj_set_scrollable(root, true);
        lv_obj_set_scroll_dir(root, LV_DIR_VER);
        lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_hor(root, OS_MARGIN, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(root, 18, LV_PART_MAIN);
        lv_obj_set_style_pad_row(root, 16, LV_PART_MAIN);
    }
    if (!s_detail_updating && s_map_origin && app_maps_has_return()) {
        lv_obj_t *back = lv_button_create(root);
        lv_obj_set_size(back, LV_PCT(100), OS_ROW_MIN);
        lv_obj_add_event_cb(back, return_map_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *label = lv_label_create(back);
        lv_label_set_text(label, T(T_RETURN_MAP));
        lv_obj_center(label);
    }

    const rid_aircraft_t *a = detail_find();

    if (!a) {
        /* It aged out while the detail was open. Say so rather than freezing a
         * copy of what it was. */
        s_detail_shape = 0;
        note(root, T(T_EMPTY), OS_C_SHEET, OS_C_DIM);
        return;
    }

    char buf[96];
    lv_obj_t *title = s_detail_updating ? s_detail_title : lv_label_create(root);
    s_detail_title = title;
    if (a->uas_id[0]) {
        detail_text(title, a->uas_id);
    } else {
        /* Same rule as the list, and through the same function, so the two
         * cannot drift apart again. */
        rid_key(a, buf, sizeof buf);
        detail_text(title, buf);
    }
    if (!s_detail_updating) {
        lv_obj_set_style_text_font(title, &aether_font_32, LV_PART_MAIN);
        lv_obj_set_style_text_color(title, lv_color_hex(OS_C_WHITE), LV_PART_MAIN);
        lv_label_set_long_mode(title, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(title, LV_PCT(100));
    }

    if (a->has_addr) {
        snprintf(buf, sizeof buf, "%02X:%02X:%02X:%02X:%02X:%02X · %lu %s", a->addr[0], a->addr[1],
            a->addr[2], a->addr[3], a->addr[4], a->addr[5], (unsigned long)a->msg_count, T(T_MSGS));
        lv_obj_t *sub = s_detail_updating ? s_detail_sub : lv_label_create(root);
        s_detail_sub = sub;
        detail_text(sub, buf);
        lv_obj_set_style_text_color(sub, lv_color_hex(OS_C_DIM), LV_PART_MAIN);
        lv_obj_set_style_text_font(sub, &aether_font_20, LV_PART_MAIN);
        lv_obj_set_width(sub, LV_PCT(100));
        lv_label_set_long_mode(sub, LV_LABEL_LONG_MODE_WRAP);
    }

    columns_build(root);

    const ODID_UAS_Data *o = &a->odid;

    /* --- identification --- */
    lv_obj_t *g = detail_group(s_detail_left, T(T_G_IDENT));
    if (o->BasicIDValid[0]) {
        detail_kv(g, T_UATYPE, ua_type_str(o->BasicID[0].UAType), OS_C_TEXT);
        detail_kv(g, T_IDTYPE, id_type_str(o->BasicID[0].IDType), OS_C_TEXT);
    }
    detail_kv(g, T_TECH, odid_tech_name((odid_tech_t)a->tech), 0xc4b5fd);
    os_fmt_dbm(buf, sizeof buf, a->rssi);
    detail_kv(g, T_SIGNAL, buf, OS_C_TEXT);

    /* --- classification, only when the aircraft declared one --- */
    if (o->SystemValid && o->System.ClassificationType == ODID_CLASSIFICATION_TYPE_EU) {
        g = detail_group(s_detail_left, T(T_G_CLASS));
        detail_kv(g, T_CLASSIF, "EU", OS_C_TEXT);
        detail_kv(g, T_CATEGORY, category_str(o->System.CategoryEU), OS_C_TEXT);
        if (o->System.ClassEU > 0) {
            snprintf(buf, sizeof buf, "%s %d", T(T_CLASS), o->System.ClassEU - 1);
            detail_kv(g, T_CLASS, buf, OS_C_TEXT);
        }
    }

    /* --- position and movement --- */
    position_groups(o);

    /* --- self id --- */
    if (o->SelfIDValid) {
        g = detail_group(s_detail_right, T(T_G_SELFID));
        detail_kv(g, T_DESC_TYPE, desc_type_str(o->SelfID.DescType), OS_C_TEXT);
        detail_kv(g, T_DESC, o->SelfID.Desc, OS_C_TEXT);
    }

    /* --- operator --- */
    operator_group(o);

    /* --- reception: what we know because we heard it, not because it said so */
    reception_group(a);

    /* Handing the aircraft to Maps rather than drawing a second map here: the
     * one that exists already has the tiles, the pan and the zoom. Offered only
     * when there is a position to centre on. */
    map_button(root, a, o);

    s_detail_shape = detail_shape(a);
    s_detail_has_addr = a->has_addr;
    if (a->has_addr) {
        memcpy(s_detail_addr, a->addr, sizeof s_detail_addr);
    }
}

/* Every condition that adds widgets belongs in this signature. A new section
 * requires a rebuild; ordinary values only update existing labels. The high
 * bit distinguishes a present aircraft from the empty view. */
static uint16_t detail_shape(const rid_aircraft_t *a)
{
    const ODID_UAS_Data *o = &a->odid;
    return (
        uint16_t)(0x8000 | (o->BasicIDValid[0] ? 1 : 0) | (o->LocationValid ? 2 : 0) |
                  (o->SelfIDValid ? 4 : 0) | (o->SystemValid ? 8 : 0) | (o->OperatorIDValid ? 16 : 0) |
                  (a->has_addr ? 32 : 0) | (a->channel ? 64 : 0) |
                  (o->SystemValid && o->System.ClassificationType == ODID_CLASSIFICATION_TYPE_EU ? 128 : 0) |
                  (o->SystemValid && o->System.ClassificationType == ODID_CLASSIFICATION_TYPE_EU &&
                              o->System.ClassEU > 0
                          ? 256
                          : 0) |
                  (rid_has_position(a) ? 512 : 0));
}

static const rid_aircraft_t *detail_find(void)
{
    const rid_table_t *t = svc_scan_aircraft();
    for (size_t i = 0; i < t->n; i++) {
        char key[ODID_ID_SIZE + 1];
        rid_key(&t->e[i], key, sizeof key);
        if (strcmp(key, s_detail_id) == 0) {
            return &t->e[i];
        }
    }
    /* Basic ID can promote an entry initially opened under its MAC key. */
    if (s_detail_has_addr) {
        for (size_t i = 0; i < t->n; i++) {
            if (t->e[i].has_addr && memcmp(t->e[i].addr, s_detail_addr, 6) == 0) {
                rid_key(&t->e[i], s_detail_id, sizeof s_detail_id);
                return &t->e[i];
            }
        }
    }
    return NULL;
}

static void detail_tick(lv_timer_t *t)
{
    LV_UNUSED(t);
    svc_scan_poll(lv_tick_get());

    lv_obj_t *root = s_detail_root;
    if (!root) {
        return;
    }
    const rid_aircraft_t *a = detail_find();
    uint16_t shape = a ? detail_shape(a) : 0;
    int32_t keep = lv_obj_get_scroll_y(root);
    if (shape != s_detail_shape) {
        lv_obj_clean(root);
        s_detail_columns = s_detail_left = s_detail_right = NULL;
        memset(s_detail_values, 0, sizeof s_detail_values);
        s_detail_title = s_detail_sub = NULL;
        detail_build(root);
    } else if (a) {
        s_detail_updating = true;
        detail_build(root);
        s_detail_updating = false;
    }
    lv_obj_update_layout(root);
    lv_obj_scroll_to_y(root, keep, LV_ANIM_OFF);
}

static void detail_create(lv_obj_t *root)
{
    s_detail_root = root;
    s_detail_has_addr = false;
    detail_build(root);
    lv_obj_add_event_cb(root, detail_resize, LV_EVENT_SIZE_CHANGED, NULL);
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
    s_detail_root = s_detail_columns = s_detail_left = s_detail_right = NULL;
    memset(s_detail_values, 0, sizeof s_detail_values);
    s_detail_title = s_detail_sub = NULL;
    s_detail_value_n = 0;
    s_detail_has_addr = false;
}

void traffic_rid_detail_destroy(void)
{
    detail_destroy();
}

void traffic_rid_open(const char *key)
{
    if (!key || !key[0]) {
        return;
    }
    s_map_origin = false;
    snprintf(s_detail_id, sizeof s_detail_id, "%s", key);
    os_view_t v = {.on_create = detail_create, .on_destroy = detail_destroy};
    os_view_push(&v);
}

/* ------------------------------------------------------------------ items */

size_t traffic_rid_items(tr_item_t *out, size_t cap, bool ref, double rlat, double rlon, uint32_t now)
{
    svc_scan_poll(now);
    const rid_table_t *t = svc_scan_aircraft();
    size_t n = 0;
    for (size_t i = 0; i < t->n && n < cap; i++) {
        const rid_aircraft_t *a = &t->e[i];
        tr_item_t *it = &out[n++];
        memset(it, 0, sizeof *it);
        it->src = TR_RID;
        /* Keyed the way the table is: by UAS ID when it has one, by address
         * until then -- a Location message carries no identity. */
        rid_key(a, it->key, sizeof it->key);
        snprintf(it->title, sizeof it->title, "%s", it->key);
        it->title_dim = a->uas_id[0] == '\0';
        it->mark = air_mark_rid(a);
        const bool located = rid_has_position(a);
        if (located) {
            snprintf(it->sub, sizeof it->sub, "%s", status_str(a->odid.Location.Status));
            os_fmt_unit(it->alt, sizeof it->alt, a->odid.Location.Height, 0, "m");
            it->alt_colour = OS_C_TEXT;
        }
        it->alarm = located && a->odid.Location.Status == ODID_STATUS_EMERGENCY;
        if (located && ref) {
            const double d =
                adsb_distance_m(rlat, rlon, a->odid.Location.Latitude, a->odid.Location.Longitude);
            const double b =
                adsb_bearing_deg(rlat, rlon, a->odid.Location.Latitude, a->odid.Location.Longitude);
            static const char *const P[] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
            char km[24];
            os_fmt_distance(km, sizeof km, d);
            snprintf(it->where, sizeof it->where, "%s %s", km, P[((int)floor((b + 22.5) / 45.0)) & 7]);
        } else if (!located) {
            snprintf(it->where, sizeof it->where, "%s", T(T_NO_POS));
            it->where_warn = true;
        }
        /* Heard over Bluetooth or Wi-Fi, which read alike at these ranges. */
        it->signal = OS_SIGNAL_BLE;
        it->rssi = a->rssi;
        it->has_pos = located;
        it->lat = a->odid.Location.Latitude;
        it->lon = a->odid.Location.Longitude;
        it->has_track =
            located && a->odid.Location.Direction >= MIN_DIR && a->odid.Location.Direction <= MAX_DIR;
        it->track_deg = a->odid.Location.Direction;
        it->colour = AIR_MARK_RID_COLOUR;
        snprintf(it->radar_name, sizeof it->radar_name, "%s", it->key);
        if (located) {
            snprintf(it->radar_alt, sizeof it->radar_alt, "%d m", (int)lroundf(a->odid.Location.Height));
        }
        it->age_ms = (uint32_t)(now - a->last_seen_ms);
    }
    return n;
}

/* The map's card asks for this: open the aircraft's detail. Same path a list
 * row takes, so the detail arrives live and complete rather than as a second,
 * thinner copy of itself. */
static void show_detail(const char *key)
{
    if (!key || !key[0]) {
        return;
    }
    snprintf(s_detail_id, sizeof s_detail_id, "%s", key);
    os_app_open(TRAFFIC_APP_ID);
    if (strcmp(os_app_current(), TRAFFIC_APP_ID) != 0) {
        return;
    }
    s_map_origin = true;
    os_view_t v = {.on_create = detail_create, .on_destroy = detail_destroy, .on_back = detail_back};
    os_view_push(&v);
}

/* Announced by the OS, not by this app: the whole value of the notification is
 * that it fires while the app is CLOSED. The string is ours because os_core
 * has no string table; the timing is os_core's because it owns the tick. */
static void announce(const char *key)
{
    os_notify_post(TRAFFIC_APP_ID, OS_NOTE_ALERT, T(T_NEW_AIRCRAFT), key);
}

void traffic_rid_register(void)
{
    app_maps_set_detail_handler(show_detail);
    os_core_set_aircraft_notifier(announce);
}
