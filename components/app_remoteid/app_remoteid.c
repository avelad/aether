/*
 * app_remoteid — the aircraft broadcasting Remote ID around you.
 *
 * ASTM F3411 obliges an aircraft to say who and where it is, in the clear, to
 * anyone listening. This shows what it said, in the six groups the standard
 * splits it into, and nothing it did not say: an absent field reads as absent
 * rather than as zero, because 0,0 is a real place in the Atlantic.
 *
 * Aircraft are keyed by UAS ID, not by transmitter address (rid_table.h). They
 * are also deliberately absent from app_ble: a drone 60 m up is not a gadget in
 * a Bluetooth list, and the same advertisement must not be counted twice.
 */
#include "app_remoteid.h"

#include <stdio.h>
#include <string.h>

#include "lvgl.h"

#include "aether_font.h"
#include "aether_icons.h"
#include "app_maps.h"
#include "os_empty.h"
#include "os_core.h"
#include "os_power.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_notify.h"
#include "os_metrics.h"
#include "rid_table.h"
#include "svc_scan.h"
#include "esp_attr.h"

/* ------------------------------------------------------------------ i18n */

#include "app_remoteid_i18n_T.inc"


static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}
static const char *rid_name(void) { return T(T_NAME); }

/* Render an ODID enum, refusing to invent a value it does not have. Every one
 * of these arrives from a stranger's transmitter, so a value outside the
 * standard is possible and must read as unknown rather than index off the end
 * of the table. */
static const char *enum_str(int base, int count, int v)
{
    if (v < 0 || v >= count) return T(T_UNKNOWN);
    return T(base + v);
}
static const char *ua_type_str(int v)   { return enum_str(T_UA_0, 16, v); }
static const char *id_type_str(int v)   { return enum_str(T_IDT_0, 5, v); }
static const char *status_str(int v)    { return enum_str(T_ST_0, 5, v); }
static const char *height_ref_str(int v){ return enum_str(T_HR_0, 2, v); }
static const char *category_str(int v)  { return enum_str(T_CAT_0, 4, v); }
static const char *desc_type_str(int v) { return enum_str(T_DT_0, 3, v); }
static const char *op_loc_str(int v)    { return enum_str(T_OL_0, 3, v); }

/* ----------------------------------------------------------------- state */

static lv_obj_t   *s_root, *s_list, *s_count;
static lv_obj_t   *s_position;
static lv_timer_t *s_tick;
static bool        s_was_wide;
static char        s_detail_id[ODID_ID_SIZE + 1];
static bool s_map_origin;
static bool detail_back(void) { return s_map_origin && app_maps_return(); }
static void return_map_cb(lv_event_t *e) { (void)e; detail_back(); }

/* One row per aircraft, reconciled rather than rebuilt — the same rule app_ble
 * had to learn: destroying rows under a finger loses both the tap and the
 * scroll position. */
typedef struct {
    char      uas_id[ODID_ID_SIZE + 1];
    lv_obj_t *row, *title, *tags, *status, *motion, *height, *speed, *right_top, *right_bot;
    bool has_addr;
    uint8_t addr[6];
    bool      live;
} rrow_t;
EXT_RAM_BSS_ATTR static rrow_t  s_rows[RID_MAX];
static size_t  s_row_n;
static lv_obj_t *s_header, *s_bar;
static lv_obj_t *s_empty;

static char dec_sep(void) { return os_i18n_lang() == OS_LANG_EN ? '.' : ','; }

/* A coordinate with the language's own decimal mark. printf gives a period
 * whatever the locale, and the rest of this OS uses a comma in five of six
 * languages. */
static void fmt_coord(char *out, size_t cap, double v)
{
    snprintf(out, cap, "%.6f", v);
    if (dec_sep() != '.') for (char *p = out; *p; p++) if (*p == '.') *p = dec_sep();
}
static void fmt_1dp(char *out, size_t cap, double v, const char *unit)
{
    snprintf(out, cap, "%.1f %s", v, unit);
    if (dec_sep() != '.') for (char *p = out; *p; p++) if (*p == '.') *p = dec_sep();
}

/* The accuracy enums are ranges, not numbers, and the standard's ladder is not
 * uniform. Rendering them from a table keeps "< 3 m" out of the translations —
 * a metre is a metre in all six languages. */
static const char *horiz_acc_str(int v)
{
    static const char *const M[] = {"", "< 18,5 km", "< 7,4 km", "< 3,7 km", "< 1,85 km",
        "< 926 m", "< 555 m", "< 185 m", "< 92 m", "< 30 m", "< 10 m", "< 3 m", "< 1 m"};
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
    if (v <= 0 || v > 15) return "—";
    snprintf(b, sizeof b, "< %d%c%d s", v / 10, dec_sep(), v % 10);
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
static const int32_t s_field_cols[] = { LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST };
static const int32_t s_field_rows[] = {
    LV_GRID_CONTENT, LV_GRID_CONTENT, LV_GRID_CONTENT, LV_GRID_CONTENT,
    LV_GRID_CONTENT, LV_GRID_CONTENT, LV_GRID_CONTENT, LV_GRID_CONTENT,
    LV_GRID_TEMPLATE_LAST
};
static unsigned s_field_slot;
static bool s_field_position;

static lv_obj_t *group(lv_obj_t *parent, const char *title)
{
    lv_obj_t *card = plain(parent);
    lv_obj_set_width(card, LV_PCT(100));
    lv_obj_set_height(card, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_radius(card, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_all(card, 18, LV_PART_MAIN);
    lv_obj_set_style_pad_row(card, 18, LV_PART_MAIN);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);

    lv_obj_t *caption = lv_label_create(card);
    lv_label_set_text(caption, title);
    lv_obj_set_width(caption, LV_PCT(100));
    lv_obj_set_style_text_font(caption, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(caption, lv_color_hex(0xa5b0be), LV_PART_MAIN);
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
    case T_STATUS: case T_LAT: case T_LON:
    case T_DESC_TYPE: case T_DESC: case T_OP_ID: case T_OP_LOC:
    case T_OP_LAT: case T_OP_LON: case T_TECHS_SEEN:
        return true;
    default:
        return false;
    }
}

static lv_obj_t *kv(lv_obj_t *parent, int key, const char *value, uint32_t color)
{
    bool full = field_full_width(key);
    if (full && (s_field_slot & 1)) s_field_slot++;
    lv_obj_t *field = plain(parent);
    lv_obj_set_height(field, LV_SIZE_CONTENT);
    lv_obj_set_grid_cell(field, LV_GRID_ALIGN_STRETCH, full ? 0 : s_field_slot % 2,
                         full ? 2 : 1, LV_GRID_ALIGN_START, s_field_slot / 2, 1);
    s_field_slot += full ? 2 : 1;
    lv_obj_set_style_pad_row(field, 6, LV_PART_MAIN);
    lv_obj_set_flex_flow(field, LV_FLEX_FLOW_COLUMN);

    lv_obj_t *label = lv_label_create(field);
    lv_label_set_text(label, T(key));
    lv_obj_set_width(label, LV_PCT(100));
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(label, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, lv_color_hex(0x98a5b4), LV_PART_MAIN);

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
    if (!s_detail_columns) return;
    s_detail_wide = lv_display_get_horizontal_resolution(NULL) >
                    lv_display_get_vertical_resolution(NULL);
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
    if (strcmp(lv_label_get_text(label), text) != 0)
        lv_label_set_text(label, text);
}

static lv_obj_t *detail_group(lv_obj_t *parent, const char *title)
{
    return s_detail_updating ? parent : group(parent, title);
}

static lv_obj_t *detail_kv(lv_obj_t *parent, int key,
                           const char *value, uint32_t color)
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

static void detail_build(lv_obj_t *root)
{
    s_detail_value_n = 0;
    if (!s_detail_updating) {
        lv_obj_set_scrollable(root, true);
        lv_obj_set_scroll_dir(root, LV_DIR_VER);
        lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_all(root, 18, LV_PART_MAIN);
        lv_obj_set_style_pad_row(root, 16, LV_PART_MAIN);
    }
    if (!s_detail_updating && s_map_origin && app_maps_has_return()) {
        lv_obj_t *back = lv_button_create(root);
        lv_obj_set_size(back, LV_PCT(100), OS_ROW_MIN);
        lv_obj_add_event_cb(back, return_map_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *label = lv_label_create(back);
        lv_label_set_text(label, T(T_RETURN_MAP)); lv_obj_center(label);
    }

    const rid_aircraft_t *a = detail_find();

    if (!a) {
        /* It aged out while the detail was open. Say so rather than freezing a
         * copy of what it used to be. */
        s_detail_shape = 0;
        note(root, T(T_EMPTY), 0x1c2128, 0x8a949e);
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
        lv_obj_set_style_text_color(title, lv_color_hex(0xffffff), LV_PART_MAIN);
        lv_label_set_long_mode(title, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(title, LV_PCT(100));
    }

    if (a->has_addr) {
        snprintf(buf, sizeof buf, "%02X:%02X:%02X:%02X:%02X:%02X · %lu %s",
                 a->addr[0], a->addr[1], a->addr[2], a->addr[3], a->addr[4], a->addr[5],
                 (unsigned long)a->msg_count, T(T_MSGS));
        lv_obj_t *sub = s_detail_updating ? s_detail_sub : lv_label_create(root);
        s_detail_sub = sub;
        detail_text(sub, buf);
        lv_obj_set_style_text_color(sub, lv_color_hex(0x9ba7b5), LV_PART_MAIN);
        lv_obj_set_style_text_font(sub, &aether_font_20, LV_PART_MAIN);
        lv_obj_set_width(sub, LV_PCT(100));
        lv_label_set_long_mode(sub, LV_LABEL_LONG_MODE_WRAP);
    }

    if (!s_detail_updating) {
        s_detail_columns = plain(root);
        lv_obj_set_width(s_detail_columns, LV_PCT(100));
        lv_obj_set_height(s_detail_columns, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_row(s_detail_columns, 18, LV_PART_MAIN);
        lv_obj_set_flex_align(s_detail_columns, LV_FLEX_ALIGN_SPACE_BETWEEN,
                             LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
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

    const ODID_UAS_Data *o = &a->odid;

    /* --- identification --- */
    lv_obj_t *g = detail_group(s_detail_left, T(T_G_IDENT));
    if (o->BasicIDValid[0]) {
        detail_kv(g, T_UATYPE, ua_type_str(o->BasicID[0].UAType), 0xe6edf3);
        detail_kv(g, T_IDTYPE, id_type_str(o->BasicID[0].IDType), 0xe6edf3);
    }
    detail_kv(g, T_TECH, odid_tech_name((odid_tech_t)a->tech), 0xc4b5fd);
    snprintf(buf, sizeof buf, "%d dBm", a->rssi);
    detail_kv(g, T_SIGNAL, buf, a->rssi > -60 ? 0x3fb950 : 0xe6edf3);

    /* --- classification, only when the aircraft declared one --- */
    if (o->SystemValid && o->System.ClassificationType == ODID_CLASSIFICATION_TYPE_EU) {
        g = detail_group(s_detail_left, T(T_G_CLASS));
        detail_kv(g, T_CLASSIF, "EU", 0xe6edf3);
        detail_kv(g, T_CATEGORY, category_str(o->System.CategoryEU), 0xe6edf3);
        if (o->System.ClassEU > 0) {
            snprintf(buf, sizeof buf, "%s %d", T(T_CLASS), o->System.ClassEU - 1);
            detail_kv(g, T_CLASS, buf, 0xe6edf3);
        }
    }

    /* --- position and movement --- */
    if (o->LocationValid) {
        g = detail_group(s_detail_left, T(T_G_POS));
        detail_kv(g, T_STATUS, status_str(o->Location.Status),
           o->Location.Status == ODID_STATUS_AIRBORNE ? 0x7ee2a0 :
           o->Location.Status == ODID_STATUS_EMERGENCY ? 0xff9d9d : 0xe6edf3);
        fmt_coord(buf, sizeof buf, o->Location.Latitude);  detail_kv(g, T_LAT, buf, 0xe6edf3);
        fmt_coord(buf, sizeof buf, o->Location.Longitude); detail_kv(g, T_LON, buf, 0xe6edf3);
        fmt_1dp(buf, sizeof buf, o->Location.AltitudeBaro, "m"); detail_kv(g, T_ALT_BARO, buf, 0xe6edf3);
        fmt_1dp(buf, sizeof buf, o->Location.AltitudeGeo, "m");  detail_kv(g, T_ALT_GEO, buf, 0xe6edf3);
        fmt_1dp(buf, sizeof buf, o->Location.Height, "m");       detail_kv(g, T_HEIGHT, buf, 0xe6edf3);
        detail_kv(g, T_HEIGHT_REF, height_ref_str(o->Location.HeightType), 0xe6edf3);
        fmt_1dp(buf, sizeof buf, o->Location.SpeedHorizontal, "m/s"); detail_kv(g, T_SPEED_H, buf, 0xe6edf3);
        fmt_1dp(buf, sizeof buf, o->Location.SpeedVertical, "m/s");   detail_kv(g, T_SPEED_V, buf, 0xe6edf3);
        snprintf(buf, sizeof buf, "%d°", (int)(o->Location.Direction + 0.5f));
        detail_kv(g, T_DIRECTION, buf, 0xe6edf3);

        /* --- accuracy --- */
        g = detail_group(s_detail_left, T(T_G_ACC));
        detail_kv(g, T_ACC_H, horiz_acc_str(o->Location.HorizAccuracy), 0xe6edf3);
        detail_kv(g, T_ACC_V, vert_acc_str(o->Location.VertAccuracy), 0xe6edf3);
        detail_kv(g, T_ACC_BARO, vert_acc_str(o->Location.BaroAccuracy), 0xe6edf3);
        detail_kv(g, T_ACC_SPEED, speed_acc_str(o->Location.SpeedAccuracy), 0xe6edf3);
        detail_kv(g, T_ACC_TIME, time_acc_str(o->Location.TSAccuracy), 0xe6edf3);
    }

    /* --- self id --- */
    if (o->SelfIDValid) {
        g = detail_group(s_detail_right, T(T_G_SELFID));
        detail_kv(g, T_DESC_TYPE, desc_type_str(o->SelfID.DescType), 0xe6edf3);
        detail_kv(g, T_DESC, o->SelfID.Desc, 0xe6edf3);
    }

    /* --- operator --- */
    if (o->OperatorIDValid || o->SystemValid) {
        g = detail_group(s_detail_right, T(T_G_OPERATOR));
        if (o->OperatorIDValid) detail_kv(g, T_OP_ID, o->OperatorID.OperatorId, 0xe6edf3);
        if (o->SystemValid) {
            detail_kv(g, T_OP_LOC, op_loc_str(o->System.OperatorLocationType), 0xe6edf3);
            fmt_coord(buf, sizeof buf, o->System.OperatorLatitude);
            detail_kv(g, T_OP_LAT, buf, 0xe6edf3);
            fmt_coord(buf, sizeof buf, o->System.OperatorLongitude);
            detail_kv(g, T_OP_LON, buf, 0xe6edf3);
            fmt_1dp(buf, sizeof buf, o->System.OperatorAltitudeGeo, "m");
            detail_kv(g, T_OP_ALT, buf, 0xe6edf3);
            if (o->System.AreaCount > 1) {
                snprintf(buf, sizeof buf, "%u", (unsigned)o->System.AreaCount);
                detail_kv(g, T_OP_AREA, buf, 0xe6edf3);
            } else {
                detail_kv(g, T_OP_AREA, T(T_UNDECLARED), 0x6b7480);
            }
        }
    }

    /* --- reception: what we know because we heard it, not because it said so */
    g = detail_group(s_detail_right, T(T_G_RX));
    buf[0] = '\0';
    for (int i = 0; i < ODID_TECH_COUNT; i++) {
        if (!(a->tech_seen & (1u << i))) continue;
        if (buf[0]) strncat(buf, ", ", sizeof buf - strlen(buf) - 1);
        strncat(buf, odid_tech_name((odid_tech_t)i), sizeof buf - strlen(buf) - 1);
    }
    detail_kv(g, T_TECHS_SEEN, buf[0] ? buf : T(T_UNKNOWN), 0xe6edf3);
    if (a->channel) {
        snprintf(buf, sizeof buf, "%u", (unsigned)a->channel);
        detail_kv(g, T_CHANNEL, buf, 0xe6edf3);
    }
    snprintf(buf, sizeof buf, "%lu", (unsigned long)a->msg_count);
    detail_kv(g, T_MSGS, buf, 0xe6edf3);
    snprintf(buf, sizeof buf, T(T_AGO_FMT),
             (unsigned long)((uint32_t)(lv_tick_get() - a->last_seen_ms) / 1000u));
    detail_kv(g, T_SEEN, buf, 0xa0adbc);

    /* Handing the aircraft to Maps rather than drawing a second map here: the
     * one that exists already has the tiles, the pan and the zoom. Offered only
     * when there is a position to centre on. */
    if (rid_has_position(a)) {
        s_map_lat = o->Location.Latitude;
        s_map_lon = o->Location.Longitude;
        /* Opened from the map's card, "Back to map" at the top is already
         * the way there: a second map button would be the same place twice. */
        if (!s_detail_updating && !(s_map_origin && app_maps_has_return())) {
            lv_obj_t *b = lv_button_create(root);
            lv_obj_set_width(b, LV_PCT(100));
            lv_obj_set_height(b, 50);
            lv_obj_set_style_bg_color(b, lv_color_hex(0x1f3b63), LV_PART_MAIN);
            lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
            lv_obj_add_event_cb(b, map_open, LV_EVENT_CLICKED, NULL);
            lv_obj_t *bl = lv_label_create(b);
            lv_label_set_text(bl, T(T_MAP));
            lv_obj_set_style_text_color(bl, lv_color_hex(0x8ab4f8), LV_PART_MAIN);
            lv_obj_center(bl);
        }
    }

    s_detail_shape = detail_shape(a);
    s_detail_has_addr = a->has_addr;
    if (a->has_addr) memcpy(s_detail_addr, a->addr, sizeof s_detail_addr);
}


/* Every condition that adds widgets belongs in this signature. A new section
 * requires a rebuild; ordinary values only update existing labels. The high
 * bit distinguishes a present aircraft from the empty view. */
static uint16_t detail_shape(const rid_aircraft_t *a)
{
    const ODID_UAS_Data *o = &a->odid;
    return (uint16_t)(0x8000 | (o->BasicIDValid[0] ? 1 : 0) | (o->LocationValid ? 2 : 0) |
                     (o->SelfIDValid ? 4 : 0) | (o->SystemValid ? 8 : 0) |
                     (o->OperatorIDValid ? 16 : 0) |
                     (a->has_addr ? 32 : 0) | (a->channel ? 64 : 0) |
                     (o->SystemValid && o->System.ClassificationType == ODID_CLASSIFICATION_TYPE_EU ? 128 : 0) |
                     (o->SystemValid && o->System.ClassificationType == ODID_CLASSIFICATION_TYPE_EU && o->System.ClassEU > 0 ? 256 : 0) |
                     (rid_has_position(a) ? 512 : 0));
}

static const rid_aircraft_t *detail_find(void)
{
    const rid_table_t *t = svc_scan_aircraft();
    for (size_t i = 0; i < t->n; i++) {
        char key[ODID_ID_SIZE + 1];
        rid_key(&t->e[i], key, sizeof key);
        if (strcmp(key, s_detail_id) == 0) return &t->e[i];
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
    if (!root) return;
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
    if (s_detail_tick) lv_timer_delete(s_detail_tick);
    s_detail_tick = lv_timer_create(detail_tick, 1000, NULL);
}

static void detail_destroy(void)
{
    if (s_detail_tick) { lv_timer_delete(s_detail_tick); s_detail_tick = NULL; }
    s_detail_root = s_detail_columns = s_detail_left = s_detail_right = NULL;
    memset(s_detail_values, 0, sizeof s_detail_values);
    s_detail_title = s_detail_sub = NULL;
    s_detail_value_n = 0;
    s_detail_has_addr = false;
}

static void row_clicked(lv_event_t *ev)
{
    const char *id = lv_event_get_user_data(ev);
    s_map_origin = false;
    snprintf(s_detail_id, sizeof s_detail_id, "%s", id);
    os_haptic_tick();
    os_view_t v = {                    .on_create = detail_create,
                    .on_destroy = detail_destroy };
    os_view_push(&v);
}

/* ----------------------------------------------------------------- list */

static rrow_t *rrow_find(const char *id)
{
    for (size_t i = 0; i < RID_MAX; i++)
        if (s_rows[i].row && strcmp(s_rows[i].uas_id, id) == 0) return &s_rows[i];
    return NULL;
}

static lv_obj_t *card_label(lv_obj_t *parent, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_width(label, LV_PCT(100));
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(label, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, lv_color_hex(color), LV_PART_MAIN);
    return label;
}

static void cards_layout(void)
{
    if (!s_list) return;
    int32_t width = lv_obj_get_content_width(s_list);
    if (s_was_wide) width = (width - 24) / 2;
    if (width <= 0) return;
    for (size_t i = 0; i < RID_MAX; i++)
        if (s_rows[i].row) lv_obj_set_width(s_rows[i].row, width);
}

static void cards_resize(lv_event_t *event)
{
    LV_UNUSED(event);
    cards_layout();
}

static lv_obj_t *card_pair(lv_obj_t *parent)
{
    lv_obj_t *pair = plain(parent);
    lv_obj_set_width(pair, LV_PCT(100));
    lv_obj_set_height(pair, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(pair, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(pair, 16, LV_PART_MAIN);
    return pair;
}

static void rrow_build(rrow_t *r, lv_obj_t *parent)
{
    lv_obj_t *row = lv_obj_create(parent);
    r->row = row;
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(row, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(row, lv_color_hex(0x29323e), LV_PART_MAIN);
    lv_obj_set_style_radius(row, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_all(row, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_row(row, 14, LV_PART_MAIN);
    lv_obj_set_scrollable(row, false);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_COLUMN);
    lv_obj_add_event_cb(row, row_clicked, LV_EVENT_CLICKED, r->uas_id);

    r->title = card_label(row, &aether_font_26, 0xffffff);
    lv_obj_t *meta = card_pair(row);
    r->tags = card_label(meta, &aether_font_20, 0xc4b5fd);
    r->status = card_label(meta, &aether_font_20, 0x7ee2a0);
    lv_obj_set_width(r->tags, 0);
    lv_obj_set_flex_grow(r->tags, 1);
    lv_obj_set_width(r->status, 0);
    lv_obj_set_flex_grow(r->status, 1);
    lv_obj_set_style_text_align(r->status, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);

    r->motion = card_pair(row);
    lv_obj_set_style_pad_top(r->motion, 12, LV_PART_MAIN);
    int keys[] = {T_HEIGHT, T_SPEED_H};
    lv_obj_t **values[] = {&r->height, &r->speed};
    for (size_t i = 0; i < 2; i++) {
        lv_obj_t *measure = plain(r->motion);
        lv_obj_set_size(measure, 0, LV_SIZE_CONTENT);
        lv_obj_set_flex_grow(measure, 1);
        lv_obj_set_flex_flow(measure, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(measure, 6, LV_PART_MAIN);
        lv_obj_t *caption = card_label(measure, &aether_font_20, 0xa0adbc);
        lv_label_set_text(caption, T(keys[i]));
        *values[i] = card_label(measure, &aether_font_32, 0xe6edf3);
        if (i) {
            lv_obj_set_style_text_align(caption, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
            lv_obj_set_style_text_align(*values[i], LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
        }
    }

    lv_obj_t *reception = card_pair(row);
    lv_obj_set_style_pad_top(reception, 16, LV_PART_MAIN);
    lv_obj_set_style_border_width(reception, 1, LV_PART_MAIN);
    lv_obj_set_style_border_side(reception, LV_BORDER_SIDE_TOP, LV_PART_MAIN);
    lv_obj_set_style_border_color(reception, lv_color_hex(0x29323e), LV_PART_MAIN);
    r->right_top = card_label(reception, &aether_font_20, 0xe6edf3);
    r->right_bot = card_label(reception, &aether_font_20, 0xa0adbc);
    lv_obj_set_width(r->right_top, 0);
    lv_obj_set_flex_grow(r->right_top, 1);
    lv_obj_set_width(r->right_bot, 0);
    lv_obj_set_flex_grow(r->right_bot, 1);
    lv_obj_set_style_text_align(r->right_bot, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    cards_layout();
}

static void rrow_paint(rrow_t *r, const rid_aircraft_t *a, uint32_t now)
{
    char buf[96];
    rid_key(a, buf, sizeof buf);
    detail_text(r->title, buf);
    lv_obj_set_style_text_color(r->title, lv_color_hex(a->uas_id[0] ? 0xffffff : 0x9aa4b2), LV_PART_MAIN);
    detail_text(r->tags, odid_tech_name((odid_tech_t)a->tech));
    bool located = rid_has_position(a);
    detail_text(r->status, located ? status_str(a->odid.Location.Status) : T(T_NO_POS));
    lv_obj_set_style_text_color(r->status, lv_color_hex(!located ? 0xf0b849 :
        a->odid.Location.Status == ODID_STATUS_AIRBORNE ? 0x7ee2a0 :
        a->odid.Location.Status == ODID_STATUS_EMERGENCY ? 0xff9d9d : 0xb3becb), LV_PART_MAIN);
    if (located) {
        lv_obj_set_hidden(r->motion, false);
        fmt_1dp(buf, sizeof buf, a->odid.Location.Height, "m");
        detail_text(r->height, buf);
        fmt_1dp(buf, sizeof buf, a->odid.Location.SpeedHorizontal, "m/s");
        detail_text(r->speed, buf);
    } else lv_obj_set_hidden(r->motion, true);
    snprintf(buf, sizeof buf, "%d dBm", a->rssi);
    detail_text(r->right_top, buf);
    lv_obj_set_style_text_color(r->right_top,
        lv_color_hex(a->rssi > -60 ? 0x3fb950 : 0xe6edf3), LV_PART_MAIN);
    snprintf(buf, sizeof buf, T(T_AGO_FMT),
             (unsigned long)((uint32_t)(now - a->last_seen_ms) / 1000u));
    detail_text(r->right_bot, buf);
    r->has_addr = a->has_addr;
    if (a->has_addr) memcpy(r->addr, a->addr, sizeof r->addr);
}

static void empty_show(lv_obj_t *parent, bool show)
{
    if (show && !s_empty) {
        /* One of the two apps in the OS that says WHY the list is empty, which
         * is the reason os_empty takes a hint at all. */
        s_empty = os_empty(parent, T(T_EMPTY_READY), T(T_EMPTY_HINT));
        lv_obj_set_style_pad_top(s_empty, 48, LV_PART_MAIN);
        lv_obj_set_style_text_align(s_empty, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_obj_set_style_text_color(lv_obj_get_child(s_empty, 0), lv_color_hex(0xe6edf3), LV_PART_MAIN);
        lv_obj_set_style_text_font(lv_obj_get_child(s_empty, 1), &aether_font_20, LV_PART_MAIN);
        lv_obj_t *badge = lv_obj_create(s_empty);
        lv_obj_set_size(badge, 88, 88);
        lv_obj_set_style_radius(badge, 24, LV_PART_MAIN);
        lv_obj_set_style_bg_color(badge, lv_color_hex(0x18232d), LV_PART_MAIN);
        lv_obj_set_style_border_width(badge, 0, LV_PART_MAIN);
        lv_obj_set_scrollable(badge, false);
        lv_obj_set_clickable(badge, false);
        lv_obj_t *icon = lv_label_create(badge);
        lv_label_set_text(icon, AETHER_SYM_AIRPLANE);
        lv_obj_set_style_text_font(icon, &aether_icons_40, LV_PART_MAIN);
        lv_obj_set_style_text_color(icon, lv_color_hex(0x94a5b8), LV_PART_MAIN);
        lv_obj_center(icon);
        lv_obj_move_to_index(badge, 0);
        lv_obj_set_flex_align(s_empty, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    } else if (!show && s_empty) {
        lv_obj_delete(s_empty);
        s_empty = NULL;
    }
}

static void sync_list(uint32_t now)
{
    const rid_table_t *t = svc_scan_aircraft();
    empty_show(s_list, t->n == 0);

    int32_t keep = lv_obj_get_scroll_y(s_list);
    for (size_t i = 0; i < RID_MAX; i++) s_rows[i].live = false;

    for (size_t i = 0; i < t->n; i++) {
        const rid_aircraft_t *a = &t->e[i];
        /* Keyed the way the table is: by UAS ID when it has one, by address
         * until then. An aircraft first heard through a Location message has no
         * identity yet — Location does not carry one — and skipping it left the
         * header counting an aircraft the list refused to show. */
        char key[ODID_ID_SIZE + 1];
        rid_key(a, key, sizeof key);

        rrow_t *r = rrow_find(key);
        if (!r && a->has_addr) {
            for (size_t j = 0; j < RID_MAX; j++) {
                if (s_rows[j].row && !s_rows[j].live && s_rows[j].has_addr &&
                    memcmp(s_rows[j].addr, a->addr, sizeof a->addr) == 0) {
                    r = &s_rows[j];
                    snprintf(r->uas_id, sizeof r->uas_id, "%s", key);
                    break;
                }
            }
        }
        if (!r && s_row_n < RID_MAX) {
            for (size_t j = 0; j < RID_MAX; j++) {
                if (!s_rows[j].row) { r = &s_rows[j]; break; }
            }
            if (!r) continue;
            s_row_n++;
            memset(r, 0, sizeof *r);
            snprintf(r->uas_id, sizeof r->uas_id, "%s", key);
            rrow_build(r, s_list);
        }
        if (!r) continue;
        r->live = true;
        rrow_paint(r, a, now);
    }

    /* Keep slots stable: click callbacks point into each slot's ID buffer. */
    for (size_t i = 0; i < RID_MAX; i++) {
        if (!s_rows[i].row || s_rows[i].live) continue;
        lv_obj_delete(s_rows[i].row);
        memset(&s_rows[i], 0, sizeof s_rows[i]);
        s_row_n--;
    }
    lv_obj_update_layout(s_list);
    lv_obj_scroll_to_y(s_list, keep, LV_ANIM_OFF);
}

static void rows_reset(void)
{
    memset(s_rows, 0, sizeof s_rows);
    s_row_n = 0;
    s_empty = NULL;
}

static void refresh(void)
{
    if (!s_list) return;
    uint32_t now = lv_tick_get();
    svc_scan_poll(now);

    const rid_table_t *t = svc_scan_aircraft();
    size_t located = 0;
    for (size_t i = 0; i < t->n; i++) if (rid_has_position(&t->e[i])) located++;

    lv_label_set_text_fmt(s_position, "%u", (unsigned)located);

    if (s_count) {
        char line[24];
        snprintf(line, sizeof line, "%u", (unsigned)t->n);
        lv_label_set_text(s_count, line);
    }
    sync_list(now);
}

static void tick_cb(lv_timer_t *t) { LV_UNUSED(t); refresh(); }

/* ---------------------------------------------------------------- build */

static void build_face(lv_obj_t *root)
{
    const bool wide = lv_display_get_horizontal_resolution(NULL) >
                      lv_display_get_vertical_resolution(NULL);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 20, LV_PART_MAIN);

    lv_obj_t *header = plain(root);
    s_header = header;
    lv_obj_set_width(header, LV_PCT(100));
    lv_obj_set_height(header, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(header, wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(header, 20, LV_PART_MAIN);
    lv_obj_set_style_pad_column(header, 28, LV_PART_MAIN);
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_START,
                         wide ? LV_FLEX_ALIGN_CENTER : LV_FLEX_ALIGN_START,
                         LV_FLEX_ALIGN_CENTER);

    lv_obj_t *title = lv_label_create(header);
    lv_label_set_text(title, T(T_NAME));
    lv_obj_set_style_text_font(title, &aether_font_32, LV_PART_MAIN);
    lv_obj_set_style_text_color(title, lv_color_hex(0xe6edf3), LV_PART_MAIN);

    lv_obj_t *bar = plain(header);
    s_bar = bar;
    lv_obj_set_width(bar, wide ? 0 : LV_PCT(100));
    if (wide) lv_obj_set_flex_grow(bar, 1);
    lv_obj_set_height(bar, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(bar, 16, LV_PART_MAIN);
    for (int i = 0; i < 2; i++) {
        lv_obj_t *stat = lv_obj_create(bar);
        lv_obj_set_width(stat, 0);
        lv_obj_set_flex_grow(stat, 1);
        lv_obj_set_height(stat, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_color(stat, lv_color_hex(0x161e28), LV_PART_MAIN);
        lv_obj_set_style_border_width(stat, 0, LV_PART_MAIN);
        lv_obj_set_style_radius(stat, 16, LV_PART_MAIN);
        lv_obj_set_style_pad_all(stat, 16, LV_PART_MAIN);
        lv_obj_set_style_pad_row(stat, 12, LV_PART_MAIN);
        lv_obj_set_style_pad_column(stat, 16, LV_PART_MAIN);
        lv_obj_set_flex_flow(stat, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(stat, LV_FLEX_ALIGN_START,
                             LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_scrollable(stat, false);
        lv_obj_set_clickable(stat, false);
        lv_obj_t *label = lv_label_create(stat);
        lv_label_set_text(label, T(i ? T_POSITION_COUNT : T_AIRCRAFT_COUNT));
        lv_obj_set_style_text_font(label, &aether_font_20, LV_PART_MAIN);
        lv_obj_set_style_text_color(label, lv_color_hex(0x94a5b8), LV_PART_MAIN);
        lv_obj_set_width(label, 0);
        lv_obj_set_flex_grow(label, 1);
        lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_t *value = lv_label_create(stat);
        lv_obj_set_width(value, LV_SIZE_CONTENT);
        lv_obj_set_style_text_font(value, &aether_font_32, LV_PART_MAIN);
        lv_obj_set_style_text_color(value, lv_color_hex(0xe6edf3), LV_PART_MAIN);
        if (i) s_position = value;
        else s_count = value;
    }

    s_list = lv_obj_create(root);
    lv_obj_set_width(s_list, LV_PCT(100));
    lv_obj_set_flex_grow(s_list, 1);
    lv_obj_set_style_bg_opa(s_list, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_list, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_list, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_list, 0, LV_PART_MAIN);
    os_corner_list_end(s_list, 0);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_row(s_list, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_column(s_list, 24, LV_PART_MAIN);
    lv_obj_add_event_cb(s_list, cards_resize, LV_EVENT_SIZE_CHANGED, NULL);

    rows_reset();
    refresh();
}

static void on_resize(lv_event_t *ev)
{
    LV_UNUSED(ev);
    bool wide = lv_display_get_horizontal_resolution(NULL) >
                lv_display_get_vertical_resolution(NULL);
    if (wide == s_was_wide || !s_root) return;
    s_was_wide = wide;
    int32_t keep = lv_obj_get_scroll_y(s_list);
    lv_obj_set_flex_flow(s_header, wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_header, LV_FLEX_ALIGN_START,
                         wide ? LV_FLEX_ALIGN_CENTER : LV_FLEX_ALIGN_START,
                         LV_FLEX_ALIGN_CENTER);
    lv_obj_set_width(s_bar, wide ? 0 : LV_PCT(100));
    lv_obj_set_flex_grow(s_bar, wide ? 1 : 0);
    lv_obj_update_layout(s_root);
    cards_layout();
    lv_obj_update_layout(s_list);
    lv_obj_scroll_to_y(s_list, keep, LV_ANIM_OFF);
}

static void on_create(lv_obj_t *root)
{
    /* THE SCREEN STAYS ON WHILE THIS APP IS OPEN. It is here to be watched --
     * a reading that changes as you move, or a scan filling in front of you --
     * and a screen that goes dark mid-look is the app failing at its one job.
     * Released on the way out, which restarts the user's own timeout from that
     * moment. */
    os_power_wake_lock();
    s_root = root;
    s_was_wide = lv_display_get_horizontal_resolution(NULL) >
                 lv_display_get_vertical_resolution(NULL);
    build_face(root);
    lv_obj_add_event_cb(root, on_resize, LV_EVENT_SIZE_CHANGED, NULL);
    if (s_tick) lv_timer_delete(s_tick);
    s_tick = lv_timer_create(tick_cb, 1000, NULL);
}

static void on_destroy(void)
{
    os_power_wake_unlock();
    if (s_tick) { lv_timer_delete(s_tick); s_tick = NULL; }
    detail_destroy();
    rows_reset();
    s_root = s_list = s_count = s_position = s_header = s_bar = NULL;
}

static void on_resume(void) { refresh(); }

static const os_app_t REMOTEID_APP = {
    .id         = "remoteid",
    .name       = rid_name,
    .icon       = AETHER_SYM_REMOTEID,
    .color      = 0xe5484d,
    .needs_radio = OS_RADIO_RID,
    .on_create  = on_create,
    .on_destroy = on_destroy,
    .on_resume  = on_resume,
    .notifies = true,
};

/* The map's card asks for this: open Remote ID on the aircraft the card is
 * about. Same path a list row takes, so the detail arrives live and complete
 * rather than as a second, thinner copy of itself. */
static void show_detail(const char *key)
{
    if (!key || !key[0]) return;
    snprintf(s_detail_id, sizeof s_detail_id, "%s", key);
    os_app_open("remoteid");
    /* It can refuse: the app is gated on the Remote ID toggle. Pushing the
     * detail anyway would stack it on whatever app is still in front. */
    if (strcmp(os_app_current(), "remoteid") != 0) return;
    s_map_origin = true;
    os_view_t v = {                    .on_create = detail_create,
                    .on_destroy = detail_destroy, .on_back = detail_back };
    os_view_push(&v);
}

/* Announced by the OS, not by this app: the whole value of the notification is
 * that it fires while Remote ID is CLOSED. The string is ours because os_core
 * has no string table; the timing is os_core's because it owns the tick. */
static void announce(const char *key)
{
    os_notify_post("remoteid", OS_NOTE_ALERT, T(T_NEW_AIRCRAFT), key);
}

void app_remoteid_register(void)
{
    os_app_register(&REMOTEID_APP);
    app_maps_set_detail_handler(show_detail);
    os_core_set_aircraft_notifier(announce);
}
