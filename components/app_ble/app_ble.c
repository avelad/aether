/* Bluetooth scanner with one automatically read, uncached device sheet.
 * Advertisement and GATT provenance remain visible; leaving the sheet tears
 * down its request and drops the selected result. */
#include "app_ble.h"

#include <stdio.h>
#include <string.h>

#include "lvgl.h"

#include "aether_font.h"
#include "aether_icons.h"
#include "os_core.h"
#include "os_power.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_empty.h"
#include "os_modal.h"
#include "os_notify.h"
#include "scan_metrics.h"
#include "svc_gatt.h"
#include "svc_scan.h"
#include "svc_trackers.h"
#include "vendor_db.h"
#include "esp_attr.h"

/* ------------------------------------------------------------------ i18n */

#include "app_ble_i18n_T.inc"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}
static const char *ble_name(void)
{
    return T(T_NAME);
}

/* ----------------------------------------------------------------- state */

static lv_obj_t *s_root;
static lv_obj_t *s_list;
static lv_obj_t *s_count;
static lv_timer_t *s_tick;
static scan_sort_t s_sort = SCAN_SORT_SIGNAL;
/* Not persisted, on purpose. A filter is a way of looking at the room you are
 * standing in; coming back tomorrow to a list that is hiding things because of
 * a switch flicked last week is how somebody concludes the scanner is broken. */
static scan_filter_t s_filter;
static lv_obj_t *s_filter_btn;
/* Declared here rather than with the row table below: the filter sheet has to
 * force a reorder the moment a switch moves, and it is defined above it. */
static bool s_need_reorder;
static bool s_was_wide;

/* The device the detail view is showing. An index would be wrong: the table is
 * re-sorted and aged under the detail view, so the row moves. The address is
 * the identity. */
static uint8_t s_detail_addr[6];
static scan_dev_t s_detail_snapshot;

static void sync_list(lv_obj_t *parent);
static void refresh(void);
static void sheet_close(void);
static void sheet_cancel(lv_event_t *ev);
static void filter_btn_paint(void);
static void reorder_list(lv_obj_t *parent, uint32_t now_ms, bool force);

/* ----------------------------------------------------------- formatting */

static const char *addr_type_str(uint8_t t)
{
    switch (t) {
    case SCAN_ADDR_RANDOM_STATIC:
        return T(T_ADDR_STATIC);
    case SCAN_ADDR_RANDOM_RESOLVABLE:
        return T(T_ADDR_RESOLVABLE);
    case SCAN_ADDR_RANDOM_NONRESOLVABLE:
        return T(T_ADDR_NONRESOLV);
    case SCAN_ADDR_OPAQUE:
        return T(T_ADDR_OPAQUE);
    case SCAN_ADDR_PUBLIC:
    default:
        return T(T_ADDR_PUBLIC);
    }
}

static void fmt_addr(char *out, size_t cap, const uint8_t a[6])
{
    snprintf(out, cap, "%02X:%02X:%02X:%02X:%02X:%02X", a[0], a[1], a[2], a[3], a[4], a[5]);
}

/* The decimal separator follows the language, as everywhere else in this OS. */
static char dec_sep(void)
{
    return os_i18n_lang() == OS_LANG_EN ? '.' : ',';
}

static void fmt_distance(char *out, size_t cap, const scan_dev_t *d)
{
    int tx = d->has_tx_ref ? d->tx_ref : -59;
    float m = scan_distance_m((int)d->rssi.value, tx, SCAN_PLE_INDOOR);
    if (m < 10.0f) {
        int whole = (int)m;
        int frac = (int)((m - (float)whole) * 10.0f + 0.5f);
        if (frac > 9) {
            whole++;
            frac = 0;
        }
        snprintf(out, cap, "%d%c%d m", whole, dec_sep(), frac);
    } else {
        snprintf(out, cap, "%d m", (int)(m + 0.5f));
    }
}

/* A colour for signal strength, so the list reads at a glance rather than
 * needing every number parsed. */
static uint32_t rssi_color(float rssi)
{
    if (rssi > -55.0f) {
        return 0x3fb950;
    }
    if (rssi > -75.0f) {
        return 0xe6edf3;
    }
    return 0x8a949e;
}

/* ------------------------------------------------------------- detail */

static lv_obj_t *kv_row(lv_obj_t *parent, const char *k, const char *v, uint32_t color)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(row, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(row, 12, LV_PART_MAIN);
    lv_obj_set_scrollable(row, false);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *kl = lv_label_create(row);
    lv_label_set_text(kl, k);
    lv_obj_set_style_text_color(kl, lv_color_hex(0x8a949e), LV_PART_MAIN);

    lv_obj_t *vl = lv_label_create(row);
    lv_label_set_text(vl, v);
    lv_obj_set_style_text_color(vl, lv_color_hex(color), LV_PART_MAIN);
    lv_label_set_long_mode(vl, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_flex_grow(vl, 1);
    lv_obj_set_style_text_align(vl, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    return row;
}

static lv_obj_t *group(lv_obj_t *parent, const char *title)
{
    if (title) {
        lv_obj_t *h = lv_label_create(parent);
        lv_label_set_text(h, title);
        lv_obj_set_style_text_color(h, lv_color_hex(0x6b7480), LV_PART_MAIN);
        lv_obj_set_style_pad_left(h, 12, LV_PART_MAIN);
        lv_obj_set_style_pad_top(h, 10, LV_PART_MAIN);
    }
    lv_obj_t *g = lv_obj_create(parent);
    lv_obj_set_width(g, LV_PCT(100));
    lv_obj_set_height(g, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(g, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_border_width(g, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(g, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_all(g, 4, LV_PART_MAIN);
    lv_obj_set_scrollable(g, false);
    lv_obj_set_flex_flow(g, LV_FLEX_FLOW_COLUMN);
    return g;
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

/* ------------------------------------------------------------- sort sheet */

static void sheet_close(void)
{
    os_modal_close();
}

static void sheet_pick(lv_event_t *ev)
{
    s_sort = (scan_sort_t)(intptr_t)lv_event_get_user_data(ev);
    sheet_close();
    os_haptic_tick();
    if (s_list) {
        svc_scan_sort_devices(s_sort);
        sync_list(s_list);
        reorder_list(s_list, lv_tick_get(), true);
        lv_obj_scroll_to_y(s_list, 0, LV_ANIM_OFF);
    }
}

static void sheet_item(lv_obj_t *parent, const char *text, scan_sort_t how, bool sel)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_width(b, LV_PCT(100));
    lv_obj_set_height(b, 52);
    lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_border_side(b, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_border_width(b, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(b, lv_color_hex(0x262d37), LV_PART_MAIN);
    lv_obj_add_event_cb(b, sheet_pick, LV_EVENT_CLICKED, (void *)(intptr_t)how);

    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, lv_color_hex(sel ? 0xffffff : 0x4c8dff), LV_PART_MAIN);
    lv_obj_center(l);
}

static void sheet_cancel(lv_event_t *ev)
{
    LV_UNUSED(ev);
    sheet_close();
}

/* Both sheets are os_modal SHEETs: backdrop, card, radius and font are one
 * call, and identical to every other sheet in the OS. */
static lv_obj_t *sheet_shell(const char *heading)
{
    lv_obj_t *card = os_modal_open(OS_MODAL_SHEET);

    lv_obj_t *h = lv_label_create(card);
    lv_label_set_text(h, heading);
    lv_obj_set_style_text_color(h, lv_color_hex(0x6b7480), LV_PART_MAIN);
    lv_obj_set_style_align(h, LV_ALIGN_CENTER, LV_PART_MAIN);
    return card;
}

/* The button says whether anything is hidden. A filter you cannot see is on is
 * the same bug as an empty list with no explanation. */
static void filter_btn_paint(void)
{
    if (!s_filter_btn) {
        return;
    }
    lv_obj_t *l = lv_obj_get_child(s_filter_btn, 0);
    if (l) {
        lv_obj_set_style_text_color(
            l, lv_color_hex(scan_filter_any(&s_filter) ? 0xf0b849 : 0x4c8dff), LV_PART_MAIN);
    }
}

/* --- the filter sheet ---------------------------------------------------- */

static void filter_toggled(lv_event_t *ev)
{
    bool *flag = (bool *)lv_event_get_user_data(ev);
    *flag = lv_obj_has_state(lv_event_get_target(ev), LV_STATE_CHECKED);
    /* Rows appear and disappear, so the order has to be redone now rather than
     * at the next five-second tick — otherwise the list sits visibly wrong for
     * several seconds after every switch. */
    s_need_reorder = true;
    refresh();
    filter_btn_paint();
}

static void filter_clear(lv_event_t *ev)
{
    LV_UNUSED(ev);
    memset(&s_filter, 0, sizeof s_filter);
    s_need_reorder = true;
    sheet_close();
    refresh();
    filter_btn_paint();
}

static void filter_row(lv_obj_t *parent, const char *label, bool *flag)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, 52);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(row, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(row, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(row, false);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *l = lv_label_create(row);
    lv_label_set_text(l, label);
    lv_obj_set_style_text_color(l, lv_color_hex(0xe6edf3), LV_PART_MAIN);

    lv_obj_t *sw = lv_switch_create(row);
    if (*flag) {
        lv_obj_add_state(sw, LV_STATE_CHECKED);
    }
    lv_obj_add_event_cb(sw, filter_toggled, LV_EVENT_VALUE_CHANGED, flag);
}

static void filter_open(lv_event_t *ev)
{
    LV_UNUSED(ev);
    if (os_modal_is_open()) {
        return;
    }
    lv_obj_t *card = sheet_shell(T(T_FILTER));

    filter_row(card, T(T_F_NAMED), &s_filter.named);
    filter_row(card, T(T_F_CONN), &s_filter.connectable);
    filter_row(card, T(T_F_NEAR), &s_filter.near);
    filter_row(card, T(T_F_IDENT), &s_filter.identified);

    lv_obj_t *c = lv_button_create(card);
    lv_obj_set_width(c, LV_PCT(100));
    lv_obj_set_height(c, 52);
    lv_obj_set_style_bg_opa(c, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(c, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(c, filter_clear, LV_EVENT_CLICKED, NULL);
    lv_obj_t *cl = lv_label_create(c);
    lv_label_set_text(cl, T(T_F_CLEAR));
    lv_obj_set_style_text_color(cl, lv_color_hex(0x8a949e), LV_PART_MAIN);
    lv_obj_center(cl);
}

static void sort_open(lv_event_t *ev)
{
    LV_UNUSED(ev);
    if (os_modal_is_open()) {
        return;
    }
    lv_obj_t *card = sheet_shell(T(T_SORT));

    sheet_item(card, T(T_BY_SIGNAL), SCAN_SORT_SIGNAL, s_sort == SCAN_SORT_SIGNAL);
    sheet_item(card, T(T_BY_NAME), SCAN_SORT_NAME, s_sort == SCAN_SORT_NAME);
    sheet_item(card, T(T_BY_SEEN), SCAN_SORT_LAST_SEEN, s_sort == SCAN_SORT_LAST_SEEN);

    lv_obj_t *c = lv_button_create(card);
    lv_obj_set_width(c, LV_PCT(100));
    lv_obj_set_height(c, 52);
    lv_obj_set_style_bg_opa(c, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(c, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(c, sheet_cancel, LV_EVENT_CLICKED, NULL);
    lv_obj_t *cl = lv_label_create(c);
    lv_label_set_text(cl, T(T_CANCEL));
    lv_obj_set_style_text_color(cl, lv_color_hex(0x8a949e), LV_PART_MAIN);
    lv_obj_center(cl);
}

/* ---------------------------------------------------------------- list */

/* One entry per live row. The list is RECONCILED against the table, never
 * rebuilt: destroying and recreating every row each second deleted whichever
 * object a finger happened to be resting on, so most taps never became clicks,
 * and it threw away the scroll position on every tick. Values change
 * constantly; the objects showing them must not. */
typedef struct {
    uint8_t addr[6];
    lv_obj_t *row, *name, *tag, *db, *dist;
    bool live;
} row_t;
EXT_RAM_BSS_ATTR static row_t s_rows[SCAN_DEV_MAX];
static size_t s_row_n;

/* One item owns one fresh read. Layout changes never restart the request. */
static lv_obj_t *s_detail_root, *s_detail_scroll, *s_detail_status;
static lv_obj_t *s_detail_bar, *s_detail_action, *s_detail_action_label, *s_detail_scan_note;
static lv_obj_t *s_detail_info, *s_detail_no_info, *s_detail_error;
static lv_obj_t *s_detail_fields[7], *s_detail_battery;
static lv_obj_t *s_detail_services, *s_detail_service_title;
static lv_obj_t *s_detail_groups[GATT_MAX_SVC];
static lv_obj_t *s_detail_chr_value[GATT_MAX_CHR];
static lv_timer_t *s_detail_tick;
static bool s_detail_wide, s_detail_can_read;
static uint8_t s_detail_built_services, s_detail_built_chars;

static void detail_text(lv_obj_t *label, const char *text)
{
    if (strcmp(lv_label_get_text(label), text) != 0) {
        lv_label_set_text(label, text);
    }
}

static lv_obj_t *detail_label(lv_obj_t *parent, const char *text, uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_width(label, LV_PCT(100));
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    return label;
}

static lv_obj_t *detail_column(lv_obj_t *parent, int32_t width)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_set_size(obj, width, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_set_style_pad_row(obj, 12, 0);
    lv_obj_set_scrollable(obj, false);
    lv_obj_set_flex_flow(obj, LV_FLEX_FLOW_COLUMN);
    return obj;
}

static lv_obj_t *detail_value(lv_obj_t *parent, const char *key, const char *value)
{
    lv_obj_t *row = kv_row(parent, key, value, 0xe6edf3);
    if (!value[0] || strlen(value) > 24) {
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_width(lv_obj_get_child(row, 0), LV_PCT(100));
        lv_obj_set_width(lv_obj_get_child(row, 1), LV_PCT(100));
        lv_obj_set_flex_grow(lv_obj_get_child(row, 1), 0);
        lv_obj_set_style_text_align(lv_obj_get_child(row, 1), LV_TEXT_ALIGN_LEFT, 0);
    } else {
        lv_obj_set_width(lv_obj_get_child(row, 0), LV_PCT(45));
        lv_obj_set_width(lv_obj_get_child(row, 1), 0);
        lv_label_set_long_mode(lv_obj_get_child(row, 0), LV_LABEL_LONG_MODE_WRAP);
    }
    return row;
}

static const char *detail_chr_name(const char *uuid)
{
    if (!strcmp(uuid, "2A29")) {
        return T(T_MANUF);
    }
    if (!strcmp(uuid, "2A24")) {
        return T(T_MODEL);
    }
    if (!strcmp(uuid, "2A25")) {
        return T(T_SERIAL);
    }
    if (!strcmp(uuid, "2A26")) {
        return T(T_FIRMWARE);
    }
    if (!strcmp(uuid, "2A27")) {
        return T(T_HARDWARE);
    }
    if (!strcmp(uuid, "2A28")) {
        return T(T_SOFTWARE);
    }
    if (!strcmp(uuid, "2A19")) {
        return T(T_BATTERY);
    }
    return NULL;
}

static const char *detail_service_name(uint16_t uuid)
{
    switch (uuid) {
    case 0x1800:
        return T(T_SVC_ACCESS);
    case 0x1801:
        return T(T_SVC_ATTRIBUTE);
    case 0x180A:
        return T(T_DIS);
    case 0x180D:
        return T(T_SVC_HEART);
    case 0x180F:
        return T(T_BATTERY);
    case 0x1812:
        return "HID";
    case 0x1826:
        return T(T_SVC_FITNESS);
    case 0x181A:
        return T(T_SVC_ENVIRONMENT);
    case 0x1809:
        return T(T_SVC_THERMOMETER);
    case 0x1808:
        return T(T_SVC_GLUCOSE);
    case 0x1816:
        return T(T_SVC_CYCLE_SPEED);
    case 0x1818:
        return T(T_SVC_CYCLE_POWER);
    case 0x1819:
        return T(T_SVC_NAVIGATION);
    default:
        return ble_svc_name(uuid);
    }
}

static const char *detail_error_text(gatt_err_t error)
{
    switch (error) {
    case GATT_ERR_NONE:
    case GATT_ERR_AUTH:
        return "";
    case GATT_ERR_GONE:
        return T(T_FAIL_GONE);
    case GATT_ERR_CONNECT:
        return T(T_FAIL_CONN);
    case GATT_ERR_TIMEOUT:
        return T(T_FAIL_TIMEOUT);
    case GATT_ERR_DISCOVER:
        return T(T_FAIL_DISCOVER);
    case GATT_ERR_DROPPED:
        return T(T_FAIL_DROP);
    default:
        return T(T_FAIL_OTHER);
    }
}

/* The progress line, its bar and the scan note. */
static void detail_status_paint(const gatt_result_t *g)
{
    char buf[192];
    bool active = g->state == GATT_CONNECTING || g->state == GATT_DISCOVERING || g->state == GATT_READING ||
                  g->state == GATT_LIVE;
    const char *status;
    if (g->state == GATT_CONNECTING) {
        status = T(T_CONNECTING);
    } else if (g->state == GATT_DISCOVERING) {
        status = T(T_DISCOVERING);
    } else {
        status = T(T_READING);
    }
    lv_obj_set_hidden(s_detail_bar, !active);
    if (g->state == GATT_READING && g->read_total) {
        snprintf(buf, sizeof buf, "%s %u/%u", status, g->read_done, g->read_total);
        detail_text(s_detail_status, buf);
    } else {
        detail_text(s_detail_status, status);
    }
    detail_text(s_detail_scan_note, active ? T(T_SCAN_PAUSED) : T(T_SIGNAL_CAPTURED));
    lv_obj_set_style_text_color(
        s_detail_status, lv_color_hex(g->state == GATT_FAILED ? 0xff9d9d : 0x7ee2a0), 0);
}

/* The device information fields and the battery; "no information" when none. */
static void detail_fields_paint(const gatt_result_t *g)
{
    char buf[192];
    const char *fields[] = {g->manufacturer, g->model, g->firmware, g->hardware, g->serial, g->software, ""};
    bool any = g->has_battery;
    for (size_t i = 0; i < 6; i++) {
        detail_text(lv_obj_get_child(s_detail_fields[i], 1), fields[i]);
        lv_obj_set_hidden(s_detail_fields[i], !fields[i][0]);
        if (fields[i][0]) {
            any = true;
        }
    }
    if (g->has_battery) {
        snprintf(buf, sizeof buf, "%u %%", g->battery);
        detail_text(lv_obj_get_child(s_detail_battery, 1), buf);
    }
    lv_obj_set_hidden(s_detail_battery, !g->has_battery);
    lv_obj_set_hidden(s_detail_no_info, any);
}

/* Why the read stopped, or that the tables filled up. */
static void detail_error_paint(const gatt_result_t *g)
{
    bool capacity = g->svc_count == GATT_MAX_SVC || g->chr_count == GATT_MAX_CHR;
    const char *error;
    if (s_detail_snapshot.connectable && !s_detail_can_read) {
        error = T(T_TRANSPORT_OFF);
    } else if (g->state == GATT_CANCELLED) {
        error = T(T_CANCELLED);
    } else {
        error = detail_error_text(g->err);
    }
    const char *msg;
    if (error[0]) {
        msg = error;
    } else if (capacity) {
        msg = T(T_CAPACITY);
    } else {
        msg = "";
    }
    detail_text(s_detail_error, msg);
    lv_obj_set_hidden(s_detail_error, !error[0] && !capacity);
}

/* Adds the services and characteristics discovered since the last paint. */
static void detail_tree_grow(const gatt_result_t *g)
{
    char buf[192];
    while (s_detail_built_services < g->svc_count) {
        uint8_t index = s_detail_built_services++;
        unsigned uuid = 0;
        const char *name = NULL;
        if (strlen(g->svc[index].uuid) == 4 && sscanf(g->svc[index].uuid, "%x", &uuid) == 1) {
            name = detail_service_name(uuid);
        }
        snprintf(buf, sizeof buf, "%s%s%s", name ? name : "", name ? " · " : "", g->svc[index].uuid);
        s_detail_groups[index] = group(s_detail_services, NULL);
        detail_label(s_detail_groups[index], buf, 0x8ab4f8);
    }
    while (s_detail_built_chars < g->chr_count) {
        uint8_t index = s_detail_built_chars;
        const gatt_chr_t *c = &g->chr[index];
        if (c->svc >= s_detail_built_services) {
            break;
        }
        s_detail_built_chars++;
        lv_obj_t *column = detail_column(s_detail_groups[c->svc], LV_PCT(100));
        const char *name = detail_chr_name(c->uuid);
        snprintf(buf, sizeof buf, "%s%s%s", c->uuid, name ? " · " : "", name ? name : "");
        detail_label(column, buf, 0x8ab4f8);
        snprintf(buf, sizeof buf, "%s%s%s", c->props & GATT_PROP_READ ? T(T_PROP_READ) : "",
            c->props & GATT_PROP_WRITE ? T(T_PROP_WRITE) : "",
            c->props & GATT_PROP_NOTIFY ? T(T_PROP_NOTIFY) : "");
        detail_label(column, buf, 0x8a949e);
        s_detail_chr_value[index] = detail_label(column, "", 0xe6edf3);
    }
}

/* What a characteristic's value line says. */
static const char *detail_value_text(const gatt_chr_t *c)
{
    if (c->read_failed) {
        return T(T_READ_REFUSED);
    }
    if (c->has_value) {
        return c->value;
    }
    if (c->props & GATT_PROP_READ) {
        return T(T_NOT_READ);
    }
    return T(T_NO_READ_VALUE);
}

static void detail_paint(void)
{
    const gatt_result_t *g = svc_gatt_result();
    char buf[192];
    detail_status_paint(g);
    detail_fields_paint(g);
    detail_error_paint(g);
    if (!s_detail_can_read) {
        return;
    }
    snprintf(buf, sizeof buf, "%s · %u · %s · %u", T(T_SERVICES), g->svc_count, T(T_CHARACTERISTICS),
        g->chr_count);
    detail_text(s_detail_service_title, buf);
    detail_tree_grow(g);
    for (uint8_t i = 0; i < s_detail_built_chars; i++) {
        const gatt_chr_t *c = &g->chr[i];
        if (!strcmp(c->uuid, "2A19") && c->has_value && g->has_battery) {
            snprintf(buf, sizeof buf, "%u %%", g->battery);
            detail_text(s_detail_chr_value[i], buf);
        } else {
            detail_text(s_detail_chr_value[i], detail_value_text(c));
        }
    }
}

static void detail_action_cb(lv_event_t *ev);

static void detail_build(lv_obj_t *root)
{
    lv_obj_set_style_pad_all(root, 16, 0);
    lv_obj_set_style_pad_row(root, 12, 0);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(root, false);
    s_detail_built_services = s_detail_built_chars = 0;
    memset(s_detail_groups, 0, sizeof s_detail_groups);
    memset(s_detail_chr_value, 0, sizeof s_detail_chr_value);
    lv_obj_t *bar = detail_column(root, LV_PCT(100));
    s_detail_bar = bar;
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_detail_status = detail_label(bar, "", 0x7ee2a0);
    lv_obj_set_width(s_detail_status, 0);
    lv_obj_set_flex_grow(s_detail_status, 1);
    s_detail_action = lv_button_create(bar);
    lv_obj_set_size(s_detail_action, 188, OS_ROW_MIN);
    lv_obj_set_style_bg_color(s_detail_action, lv_color_hex(0x1f3b63), 0);
    lv_obj_set_style_shadow_width(s_detail_action, 0, 0);
    lv_obj_add_event_cb(s_detail_action, detail_action_cb, LV_EVENT_CLICKED, NULL);
    s_detail_action_label = lv_label_create(s_detail_action);
    lv_obj_set_width(s_detail_action_label, LV_PCT(100));
    lv_label_set_long_mode(s_detail_action_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(s_detail_action_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(s_detail_action_label, T(T_CANCEL));
    lv_obj_center(s_detail_action_label);
    s_detail_scroll = lv_obj_create(root);
    lv_obj_set_size(s_detail_scroll, LV_PCT(100), 0);
    lv_obj_set_flex_grow(s_detail_scroll, 1);
    lv_obj_set_style_bg_opa(s_detail_scroll, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_detail_scroll, 0, 0);
    lv_obj_set_style_pad_all(s_detail_scroll, 0, 0);
    lv_obj_set_style_pad_column(s_detail_scroll, 20, 0);
    lv_obj_set_scroll_dir(s_detail_scroll, LV_DIR_VER);
    bool split = s_detail_wide && s_detail_can_read;
    lv_obj_set_flex_flow(s_detail_scroll, split ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_detail_scroll, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_t *left = detail_column(s_detail_scroll, split ? LV_PCT(38) : LV_PCT(100));
    lv_obj_t *right = split ? detail_column(s_detail_scroll, LV_PCT(60)) : left;
    const scan_dev_t *d = &s_detail_snapshot;
    char buf[192];
    char addr[24];
    fmt_addr(addr, sizeof addr, d->addr);
    if (svc_trackers_is_suspect(d->addr)) {
        note(left, T(T_TRACKER), 0x2b1416, 0xff9d9d);
        note(left, T(T_TRACKER_NOTE), 0x1c2128, 0x8a949e);
    }
    lv_obj_t *title = detail_label(left, d->has_name ? d->name : T(T_UNNAMED), 0xffffff);
    lv_obj_set_style_text_font(title, &aether_display_48, 0);
    snprintf(buf, sizeof buf, "%s\n%s", addr, addr_type_str(d->addr_type));
    detail_label(left, buf, 0x8a949e);
    s_detail_info = group(left, s_detail_can_read ? T(T_DIS) : NULL);
    if (!s_detail_can_read) {
        lv_obj_set_hidden(s_detail_info, true);
    }
    const int keys[] = {T_MANUF, T_MODEL, T_FIRMWARE, T_HARDWARE, T_SERIAL, T_SOFTWARE};
    for (size_t i = 0; i < 6; i++) {
        s_detail_fields[i] = detail_value(s_detail_info, T(keys[i]), "");
        lv_obj_set_hidden(s_detail_fields[i], true);
    }
    s_detail_battery = detail_value(s_detail_info, T(T_BATTERY), "");
    s_detail_no_info = detail_label(s_detail_info, T(T_NO_IDENTITY), 0x8a949e);
    s_detail_error = detail_label(left, "", 0xff9d9d);
    lv_obj_t *adv = group(left, T(T_AD_SNAPSHOT));
    snprintf(buf, sizeof buf, "%d dBm", d->rssi_last);
    detail_value(adv, T(T_SIGNAL), buf);
    fmt_distance(buf, sizeof buf, d);
    detail_value(adv, T(T_DISTANCE), buf);
    if (d->has_tx_ref) {
        snprintf(buf, sizeof buf, "%d dBm", d->tx_ref);
    } else {
        snprintf(buf, sizeof buf, "%s", T(T_TX_GUESS));
    }
    detail_value(adv, T(T_TX_REF), buf);
    detail_value(adv, T(T_IDENT), d->kind == BLE_KIND_UNKNOWN ? T(T_KIND_UNKNOWN) : ble_kind_name(d->kind));
    detail_value(adv, T(T_CONNECTABLE), d->connectable ? T(T_YES) : T(T_NO));
    char vendor[48];
    if (d->has_company) {
        snprintf(buf, sizeof buf, "0x%04X", d->company);
        detail_value(adv, T(T_COMPANY_ID), buf);
        if (vendor_db_company(d->company, vendor, sizeof vendor)) {
            detail_value(adv, T(T_MAKER), vendor);
        }
    }
    if (d->addr_type == SCAN_ADDR_PUBLIC && vendor_db_oui(d->addr, vendor, sizeof vendor)) {
        detail_value(adv, T(T_ADDR_OWNER), vendor);
    }
    snprintf(buf, sizeof buf, "%lu", (unsigned long)d->sightings);
    detail_value(adv, T(T_SIGHTINGS), buf);
    for (uint8_t i = 0; i < d->uuid16_count; i++) {
        const char *name = detail_service_name(d->uuid16[i]);
        snprintf(buf, sizeof buf, "0x%04X%s%s", d->uuid16[i], name ? " · " : "", name ? name : "");
        detail_value(adv, T(T_ADVERTISED), buf);
    }
    if (d->uuid16_count && !d->uuid16_complete) {
        detail_label(adv, T(T_ADV_INCOMPLETE), 0xe5be7a);
    }
    if (d->has_ibeacon) {
        snprintf(buf, sizeof buf, "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X",
            d->ibeacon_uuid[0], d->ibeacon_uuid[1], d->ibeacon_uuid[2], d->ibeacon_uuid[3],
            d->ibeacon_uuid[4], d->ibeacon_uuid[5], d->ibeacon_uuid[6], d->ibeacon_uuid[7],
            d->ibeacon_uuid[8], d->ibeacon_uuid[9], d->ibeacon_uuid[10], d->ibeacon_uuid[11],
            d->ibeacon_uuid[12], d->ibeacon_uuid[13], d->ibeacon_uuid[14], d->ibeacon_uuid[15]);
        detail_value(adv, T(T_UUID), buf);
        snprintf(buf, sizeof buf, "%u / %u", d->ibeacon_major, d->ibeacon_minor);
        detail_value(adv, T(T_MAJORMINOR), buf);
    }
    if (d->has_url) {
        detail_value(adv, T(T_URL), d->url);
    }
    if (d->has_tlm) {
        snprintf(buf, sizeof buf, "%u mV", d->tlm_batt_mv);
        detail_value(adv, T(T_BATTERY), buf);
        if (d->tlm_has_temp) {
            snprintf(buf, sizeof buf, "%.1f C", (double)d->tlm_temp_c);
            detail_value(adv, T(T_TEMP), buf);
        }
        snprintf(buf, sizeof buf, "%lu s", (unsigned long)d->tlm_uptime_s);
        detail_value(adv, T(T_UPTIME), buf);
    }
    if (d->has_apple_type) {
        const char *name = ble_apple_type_name(d->apple_type);
        snprintf(buf, sizeof buf, "0x%02X%s%s", d->apple_type, name ? " · " : "", name ? name : "");
        detail_value(adv, T(T_APPLE_MSG), buf);
    }
    if (d->raw_ad_len) {
        for (uint8_t i = 0; i < d->raw_ad_len; i++) {
            snprintf(buf + i * 2, 3, "%02x", d->raw_ad[i]);
        }
        detail_value(adv, T(T_AD_BYTES), buf);
    }
    s_detail_scan_note = detail_label(left, "", 0x8a949e);
    detail_label(left, T(T_APPROX), 0xe5be7a);
    s_detail_service_title = s_detail_services = NULL;
    if (s_detail_can_read) {
        s_detail_service_title = detail_label(right, "", 0x8a949e);
        s_detail_services = detail_column(right, LV_PCT(100));
    }
    detail_paint();
}

static void detail_action_cb(lv_event_t *ev)
{
    LV_UNUSED(ev);
    os_haptic_tick();
    svc_gatt_cancel();
    detail_paint();
}

static void detail_tick_cb(lv_timer_t *timer)
{
    LV_UNUSED(timer);
    svc_gatt_poll(lv_tick_get());
    if (s_detail_root) {
        detail_paint();
    }
}

static void detail_resize(lv_event_t *ev)
{
    LV_UNUSED(ev);
    bool wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    if (!s_detail_root || wide == s_detail_wide) {
        return;
    }
    s_detail_wide = wide;
    int32_t offset = lv_obj_get_scroll_y(s_detail_scroll);
    lv_obj_clean(s_detail_root);
    detail_build(s_detail_root);
    lv_obj_scroll_to_y(s_detail_scroll, offset, LV_ANIM_OFF);
}

static void detail_create(lv_obj_t *root)
{
    s_detail_root = root;
    s_detail_wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    s_detail_can_read = s_detail_snapshot.connectable && svc_gatt_available();
    if (s_detail_can_read) {
        svc_gatt_request(s_detail_snapshot.addr, s_detail_snapshot.addr_type);
    }
    detail_build(root);
    lv_obj_add_event_cb(root, detail_resize, LV_EVENT_SIZE_CHANGED, NULL);
    s_detail_tick = lv_timer_create(detail_tick_cb, 200, NULL);
}

static void detail_destroy(void)
{
    if (s_detail_tick) {
        lv_timer_delete(s_detail_tick);
        s_detail_tick = NULL;
    }
    svc_gatt_discard();
    s_detail_root = s_detail_scroll = NULL;
    memset(&s_detail_snapshot, 0, sizeof s_detail_snapshot);
}

static void row_clicked(lv_event_t *ev)
{
    /* Row storage can move when expired devices are removed. Resolve the
     * current row object rather than keeping a pointer into a mutable slot. */
    const uint8_t *addr = NULL;
    lv_obj_t *row = lv_event_get_current_target(ev);
    for (size_t i = 0; i < s_row_n; i++) {
        if (s_rows[i].row == row) {
            addr = s_rows[i].addr;
            break;
        }
    }
    if (!addr) {
        return;
    }
    const scan_dev_table_t *table = svc_scan_devices();
    for (size_t i = 0; i < table->n; i++) {
        if (memcmp(table->e[i].addr, addr, 6) != 0) {
            continue;
        }
        memcpy(s_detail_addr, addr, 6);
        s_detail_snapshot = table->e[i];
        svc_gatt_discard();
        os_haptic_tick();
        os_view_t view = {.on_create = detail_create, .on_destroy = detail_destroy};
        os_view_push(&view);
        return;
    }
}
static lv_obj_t *s_empty;
static uint32_t s_last_reorder_ms;   /* s_need_reorder is up top: the first pass
                                       * must sort whatever the clock says, and the
                                       * filter sheet sets it too */

/* Fill in one row's labels from the table entry. Text only — nothing is
 * created, moved or destroyed here, which is the whole point. */
static void row_paint(row_t *r, const scan_dev_t *d)
{
    char buf[48];
    char addr[24];
    fmt_addr(addr, sizeof addr, d->addr);
    lv_label_set_text(r->name, d->has_name ? d->name : addr);

    if (d->kind != BLE_KIND_UNKNOWN) {
        /* The list row shows nothing at all for an unidentified device --
         * a column of "Sin identificar" would be noise. The detail says it. */
        lv_label_set_text(r->tag, d->kind == BLE_KIND_UNKNOWN ? "" : ble_kind_name(d->kind));
        lv_obj_set_hidden(r->tag, false);
    } else {
        lv_obj_set_hidden(r->tag, true);
    }

    snprintf(buf, sizeof buf, "%d dBm", (int)(d->rssi.value - 0.5f));
    lv_label_set_text(r->db, buf);
    lv_obj_set_style_text_color(r->db, lv_color_hex(rssi_color(d->rssi.value)), LV_PART_MAIN);

    fmt_distance(buf, sizeof buf, d);
    lv_label_set_text(r->dist, buf);
}

static void row_build(row_t *r, lv_obj_t *parent)
{
    lv_obj_t *row = lv_obj_create(parent);
    r->row = row;
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    /* §2's floor. A device row was 77 px — close, and still under. */
    lv_obj_set_height(row, OS_ROW_MIN);   /* §2's floor -- a HEIGHT, see os_metrics.h */
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(row, lv_color_hex(0x1b2028), LV_PART_MAIN);
    lv_obj_set_style_radius(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(row, 10, LV_PART_MAIN);
    lv_obj_set_style_text_font(row, &aether_font_26, LV_PART_MAIN);   /* §7: body */
    lv_obj_set_style_pad_hor(row, 12, LV_PART_MAIN);
    lv_obj_set_scrollable(row, false);
    lv_obj_set_clickable(row, true);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_add_event_cb(row, row_clicked, LV_EVENT_CLICKED, NULL);

    lv_obj_t *left = lv_obj_create(row);
    lv_obj_set_height(left, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(left, 1);
    lv_obj_set_style_bg_opa(left, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(left, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(left, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(left, false);
    /* A clickable child would swallow the press and do nothing with it. The
     * row is the target; its columns are decoration. */
    lv_obj_set_clickable(left, false);
    lv_obj_set_flex_flow(left, LV_FLEX_FLOW_COLUMN);

    r->name = lv_label_create(left);
    lv_obj_set_style_text_color(r->name, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_label_set_long_mode(r->name, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(r->name, LV_PCT(100));

    r->tag = lv_label_create(left);
    lv_obj_set_style_text_color(r->tag, lv_color_hex(0x8ab4f8), LV_PART_MAIN);
    lv_obj_set_style_pad_top(r->tag, 3, LV_PART_MAIN);

    lv_obj_t *right = lv_obj_create(row);
    lv_obj_set_size(right, 116, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(right, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(right, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(right, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(right, false);
    lv_obj_set_clickable(right, false);
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_COLUMN);

    /* Full width plus a right text-align, rather than trusting the flex
     * cross-axis placement: the numbers were sitting some 40 px short of the
     * edge, left-aligned inside their own column. */
    r->db = lv_label_create(right);
    lv_obj_set_width(r->db, LV_PCT(100));
    lv_obj_set_style_text_align(r->db, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);

    r->dist = lv_label_create(right);
    lv_obj_set_width(r->dist, LV_PCT(100));
    lv_obj_set_style_text_align(r->dist, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_set_style_text_color(r->dist, lv_color_hex(0x6b7480), LV_PART_MAIN);
    lv_obj_set_style_pad_top(r->dist, 3, LV_PART_MAIN);
}

static row_t *row_find(const uint8_t addr[6])
{
    for (size_t i = 0; i < s_row_n; i++) {
        if (memcmp(s_rows[i].addr, addr, 6) == 0) {
            return &s_rows[i];
        }
    }
    return NULL;
}

static void empty_show(lv_obj_t *parent, bool show)
{
    /* Rebuilt when the REASON changes, not only when it appears: the text
     * differs between the two empties and a cached box would keep the wrong
     * one. */
    static bool s_empty_filtered;
    if (show && s_empty && s_empty_filtered != scan_filter_any(&s_filter)) {
        lv_obj_delete(s_empty);
        s_empty = NULL;
    }
    if (show && !s_empty) {
        s_empty_filtered = scan_filter_any(&s_filter);
        s_empty = lv_obj_create(parent);
        lv_obj_set_width(s_empty, LV_PCT(100));
        lv_obj_set_height(s_empty, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(s_empty, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(s_empty, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(s_empty, 24, LV_PART_MAIN);
        lv_obj_set_scrollable(s_empty, false);
        lv_obj_set_flex_flow(s_empty, LV_FLEX_FLOW_COLUMN);

        /* "Nothing yet" and "nothing passes your filter" are different
         * situations and only one of them is about the radio. Showing the
         * first when the second is true is how a filter gets mistaken for a
         * dead scanner. */
        const bool filtered = scan_filter_any(&s_filter);
        const int heard = (int)svc_scan_devices()->n;
        char fbuf[128];

        if (filtered) {
            snprintf(fbuf, sizeof fbuf, T(T_EMPTY_FILT_HINT), heard);
        }
        os_empty(s_empty, filtered ? T(T_EMPTY_FILT) : T(T_EMPTY), filtered ? fbuf : T(T_EMPTY_HINT));
    } else if (!show && s_empty) {
        lv_obj_delete(s_empty);
        s_empty = NULL;
    }
}

/* Reconcile the rows against the table: update what is there, create what
 * arrived, delete what left. Nothing else is touched. */
static void sync_list(lv_obj_t *parent)
{
    const scan_dev_table_t *t = svc_scan_devices();
    empty_show(parent, scan_dev_count_passing(t, &s_filter) == 0);

    for (size_t i = 0; i < s_row_n; i++) {
        s_rows[i].live = false;
    }

    for (size_t i = 0; i < t->n && i < SCAN_DEV_MAX; i++) {
        const scan_dev_t *d = &t->e[i];
        /* Filtered out: leave it un-live, and the sweep below deletes its row.
         * Not hidden with a flag — a hidden row still takes part in the flex
         * layout's bookkeeping and in the reorder's index arithmetic, and that
         * is two chances to be subtly wrong for no gain. */
        if (!scan_dev_passes(d, &s_filter)) {
            continue;
        }
        row_t *r = row_find(d->addr);
        if (!r && s_row_n < SCAN_DEV_MAX) {
            r = &s_rows[s_row_n++];
            memset(r, 0, sizeof *r);
            memcpy(r->addr, d->addr, 6);
            row_build(r, parent);
        }
        if (!r) {
            continue;
        }
        r->live = true;
        row_paint(r, d);
    }

    for (size_t i = 0; i < s_row_n;) {
        if (s_rows[i].live) {
            i++;
            continue;
        }
        lv_obj_delete(s_rows[i].row);
        s_rows[i] = s_rows[--s_row_n];
    }
}

/* Put the rows into table order WITHOUT destroying them, so a press in flight
 * survives and the scroll offset can be restored.
 *
 * Held off to once every few seconds: sorted by signal, a live list would
 * otherwise reshuffle under the finger on every tick as RSSI wanders a dB. */
#define REORDER_EVERY_MS 5000

static void reorder_list(lv_obj_t *parent, uint32_t now_ms, bool force)
{
    /* s_last_reorder_ms starts at zero, so at app open — when the tick is still
     * under five seconds — the throttle would swallow the very first sort and
     * the list would come up in arrival order. */
    if (s_need_reorder) {
        force = true;
        s_need_reorder = false;
    }
    if (!force && (uint32_t)(now_ms - s_last_reorder_ms) < REORDER_EVERY_MS) {
        return;
    }

    const scan_dev_table_t *t = svc_scan_devices();

    /* If the order already matches there is nothing to do — the common case,
     * and skipping it keeps the scroll perfectly still. */
    /* Child index and table index are NOT the same once a filter is on: the
     * table still holds everything, the list holds what passed. Walking the
     * table and moving to index i would leave gaps and put rows in an order
     * that matches nothing. */
    bool same = true;
    int32_t at_i = 0;
    for (size_t i = 0; i < t->n; i++) {
        if (!scan_dev_passes(&t->e[i], &s_filter)) {
            continue;
        }
        row_t *r = row_find(t->e[i].addr);
        if (!r) {
            continue;
        }
        if (r->row != lv_obj_get_child(parent, at_i)) {
            same = false;
            break;
        }
        at_i++;
    }
    if (same) {
        s_last_reorder_ms = now_ms;
        return;
    }

    int32_t keep = lv_obj_get_scroll_y(parent);
    at_i = 0;
    for (size_t i = 0; i < t->n; i++) {
        if (!scan_dev_passes(&t->e[i], &s_filter)) {
            continue;
        }
        row_t *r = row_find(t->e[i].addr);
        if (r) {
            lv_obj_move_to_index(r->row, at_i++);
        }
    }
    lv_obj_scroll_to_y(parent, keep, LV_ANIM_OFF);
    s_last_reorder_ms = now_ms;
}

static void rows_reset(void)
{
    s_row_n = 0;
    s_empty = NULL;
    s_last_reorder_ms = 0;
    s_need_reorder = true;
}

static void refresh(void)
{
    if (!s_list) {
        return;
    }

    /* THE RADIO KEEPS LISTENING; THE LIST STOPS BEING REWRITTEN.
     *
     * row_paint() runs over every device in the table, and each label it sets
     * invalidates the flex column, so a full repaint lands in the middle of the
     * gesture. With the host bridge feeding five devices that was invisible;
     * with the co-processor's radio filling all sixty-four it is a stutter
     * under the finger.
     *
     * Nothing is lost by waiting: svc_scan_poll() still runs, so sightings are
     * still folded in and aged, and the rows are brought up to date the moment
     * the list comes to rest. */
    const bool scrolling = lv_obj_is_scrolling(s_list);

    svc_gatt_poll(lv_tick_get());
    svc_scan_poll(lv_tick_get());
    if (scrolling) {
        return;
    }
    svc_scan_sort_devices(s_sort);

    char buf[64];
    const scan_dev_table_t *dt = svc_scan_devices();
    /* "8 of 24" whenever a filter is on. A bare "8" would be a lie of omission:
     * the point of the count is to know how busy the room is, and a filter must
     * never make the room look emptier than it is. */
    if (scan_filter_any(&s_filter)) {
        snprintf(
            buf, sizeof buf, T(T_COUNT_FILT_FMT), (int)scan_dev_count_passing(dt, &s_filter), (int)dt->n);
    } else {
        snprintf(buf, sizeof buf, T(T_COUNT_FMT), (int)dt->n);
    }
    if (s_count) {
        char line[80];
        snprintf(line, sizeof line, "%s · %s", buf, svc_scan_active() ? T(T_ACTIVE) : T(T_PASSIVE));
        lv_label_set_text(s_count, line);
    }

    uint32_t now = lv_tick_get();
    sync_list(s_list);
    reorder_list(s_list, now, false);
}

static void tick_cb(lv_timer_t *t)
{
    LV_UNUSED(t);
    refresh();
}

/* ---------------------------------------------------------------- build */

static void build_face(lv_obj_t *root)
{
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 0, LV_PART_MAIN);

    lv_obj_t *bar = lv_obj_create(root);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x12161c), LV_PART_MAIN);
    lv_obj_set_style_border_width(bar, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(bar, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(bar, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(bar, 12, LV_PART_MAIN);
    lv_obj_set_scrollable(bar, false);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    s_count = lv_label_create(bar);
    lv_label_set_text(s_count, "");
    lv_obj_set_style_text_color(s_count, lv_color_hex(0x8a949e), LV_PART_MAIN);

    s_filter_btn = lv_button_create(bar);
    /* §2: a bar control. 53 x 32 was 4.2 x 2.6 mm. The floor applies to BOTH
     * axes, and "Filtrar" is short enough that the width was still under it. */
    lv_obj_set_height(s_filter_btn, OS_ROW_MIN);
    lv_obj_set_style_min_width(s_filter_btn, OS_TOUCH_FLOOR, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_filter_btn, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(s_filter_btn, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(s_filter_btn, 6, LV_PART_MAIN);
    lv_obj_add_event_cb(s_filter_btn, filter_open, LV_EVENT_CLICKED, NULL);
    lv_obj_t *fl = lv_label_create(s_filter_btn);
    lv_label_set_text(fl, T(T_FILTER));
    lv_obj_center(fl);
    filter_btn_paint();

    lv_obj_t *sb = lv_button_create(bar);
    lv_obj_set_height(sb, OS_ROW_MIN);   /* §2: a bar control */
    lv_obj_set_style_bg_opa(sb, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(sb, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(sb, 6, LV_PART_MAIN);
    lv_obj_add_event_cb(sb, sort_open, LV_EVENT_CLICKED, NULL);
    lv_obj_t *sl = lv_label_create(sb);
    lv_label_set_text(sl, T(T_SORT));
    lv_obj_set_style_text_color(sl, lv_color_hex(0x4c8dff), LV_PART_MAIN);
    lv_obj_center(sl);

    s_list = lv_obj_create(root);
    lv_obj_set_width(s_list, LV_PCT(100));
    lv_obj_set_flex_grow(s_list, 1);
    lv_obj_set_style_bg_opa(s_list, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_list, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_list, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_list, 0, LV_PART_MAIN);
    os_corner_list_end(s_list, 0);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);

    rows_reset();
    refresh();
}

static void on_resize(lv_event_t *ev)
{
    LV_UNUSED(ev);
    bool wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    if (wide == s_was_wide || !s_root) {
        return;
    }
    s_was_wide = wide;
    sheet_close();
    lv_obj_clean(s_root);
    s_list = NULL;
    s_count = NULL;
    s_filter_btn = NULL;
    rows_reset();
    build_face(s_root);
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
    s_was_wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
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
    sheet_close();          /* the top layer outlives the app root */
    svc_gatt_discard();
    rows_reset();
    s_root = NULL;
    s_list = NULL;
    s_count = NULL;
    s_filter_btn = NULL;
}

/* Coming back from the detail view: os_view_pop does not re-run on_create, so
 * the list would otherwise show whatever it held when the detail was pushed. */
static void on_resume(void)
{
    refresh();
}

static const os_app_t BLE_APP = {
    .id = "ble",
    .name = ble_name,
    .icon = AETHER_SYM_BLE,
    .color = 0x4c8dff,
    /* Advertisements arrive whichever mode has the Bluetooth radio powered.
     * The selected item performs a fresh GATT read through the co-processor. */
    .needs_radio = OS_RADIO_RID | OS_RADIO_BT,
    .on_create = on_create,
    .on_destroy = on_destroy,
    .on_resume = on_resume,
    .notifies = true,
};

/* The alert is the feature, not a screen — SCANNERS §9.5. It has to
 * arrive with the app closed, so the OS raises it and this only supplies the
 * words. The body carries the limitation on screen rather than in a document:
 * a tracker that rotates its address every few minutes is not caught, and a
 * detector implying otherwise is worse than none. */
static void tracker_alert(const uint8_t addr[6])
{
    char body[160];
    snprintf(body, sizeof body, "%02X:%02X:%02X:%02X:%02X:%02X\n%s", addr[0], addr[1], addr[2], addr[3],
        addr[4], addr[5], T(T_TRACKER_BODY));
    os_notify_post("ble", OS_NOTE_WARN, T(T_TRACKER_ALERT), body);
}

void app_ble_register(void)
{
    os_app_register(&BLE_APP);
    os_core_set_tracker_notifier(tracker_alert);
}
