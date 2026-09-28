/* Red — local discovery and bounded IPv4 diagnostics. The worker never touches
 * LVGL; this view only reads immutable snapshots on its own timer. */
#include "app_net.h"

#include <stdio.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "aether_font.h"
#include "aether_icons.h"
#include "esp_attr.h"
#include "lvgl.h"
#include "os_core.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_input.h"
#include "os_power.h"
#include "svc_net.h"
#include "svc_netscan.h"

#include "app_net_i18n_N.inc"

static const char *T(int id)
{
    const char *s = N_STR[os_i18n_lang()][id];
    return s ? s : N_STR[OS_LANG_EN][id];
}
static const char *app_name(void) { return T(N_NAME); }

typedef enum { V_LAN, V_SERVICES, V_PING, V_ROUTE, V_PORTS, V_COUNT } view_t;
static view_t s_view;
static lv_obj_t *s_root, *s_body, *s_status, *s_target_field;
static lv_obj_t *s_host_list, *s_detail_panel;
static lv_obj_t *s_tabs[V_COUNT];
static lv_timer_t *s_timer;
static EXT_RAM_BSS_ATTR netscan_snapshot_t s_snap;
static char s_target[96] = "";
static int s_selected = -1;
static unsigned s_last_progress, s_last_items;
static bool s_last_busy;
static uint32_t s_busy_mask, s_last_busy_mask;
static bool s_last_resolving;
static netscan_error_t s_last_error;
static int s_last_view = -1;
static bool s_wide;
static bool s_wake_held, s_editing;
static bool s_visible[NETSCAN_PORTS + 1];

static netscan_job_t view_job(view_t view)
{
    static const netscan_job_t jobs[V_COUNT] = {
        NETSCAN_SCAN, NETSCAN_MDNS, NETSCAN_PING, NETSCAN_ROUTE, NETSCAN_PORTS
    };
    return jobs[view];
}

/* Results belong to this opening of the app and, for diagnostics, to the
 * target currently shown in the input. Workers may finish after a tab change
 * or after Home, so keep their busy state but never draw an older result. */
static void snapshot_current(void)
{
    netscan_job_t job = view_job(s_view);
    svc_netscan_snapshot(job, &s_snap);
    if (!s_visible[job] ||
        (job >= NETSCAN_PING && strcmp(s_snap.target, s_target) != 0)) {
        bool busy = s_snap.busy;
        memset(&s_snap, 0, sizeof s_snap);
        s_snap.busy = busy;
    }
}

static void wake_sync(uint32_t busy_mask)
{
    bool want = busy_mask != 0;
    if (want == s_wake_held) return;
    s_wake_held = want;
    if (want) os_power_wake_lock();
    else os_power_wake_unlock();
}

static lv_obj_t *plain(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(o, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(o, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(o, 0, LV_PART_MAIN);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

static lv_obj_t *label(lv_obj_t *parent, const char *str, uint32_t color, bool big)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, str);
    lv_obj_set_style_text_color(l, lv_color_hex(color), LV_PART_MAIN);
    lv_obj_set_style_text_font(l, big ? &aether_font_26 : &aether_font_20, LV_PART_MAIN);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    if (parent == s_body) lv_obj_set_width(l, LV_PCT(100));
    return l;
}

static lv_obj_t *button(lv_obj_t *parent, const char *text, lv_event_cb_t cb, void *arg)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_height(b, OS_ROW_MIN);
    lv_obj_set_style_radius(b, 10, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x1f6feb), LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, arg);
    lv_obj_t *l = label(b, text, 0xffffff, false);
    lv_obj_center(l);
    return b;
}

static void body_build(void);

static void start_job(netscan_job_t job)
{
    if (s_target_field && job != NETSCAN_SCAN && job != NETSCAN_MDNS) {
        snprintf(s_target, sizeof s_target, "%s", lv_textarea_get_text(s_target_field));
        os_input_hide();
        lv_obj_remove_state(s_target_field, LV_STATE_FOCUSED);
    }
    s_editing = false;
    bool started = svc_netscan_start(job, s_target);
    if (started) {
        s_visible[job] = true;
        os_haptic_click();
    } else {
        svc_netscan_snapshot(job, &s_snap);
        if (s_snap.error == NETSCAN_ERROR_RESOURCE) s_visible[job] = true;
    }
    snapshot_current();
    s_busy_mask = svc_netscan_busy_mask();
    wake_sync(s_busy_mask);
    s_last_view = -1;
    body_build();
}

static void start_clicked(lv_event_t *e)
{
    start_job((netscan_job_t)(intptr_t)lv_event_get_user_data(e));
}
static void cancel_clicked(lv_event_t *e)
{
    LV_UNUSED(e);
    svc_netscan_cancel(view_job(s_view));
}

static void tab_clicked(lv_event_t *e)
{
    if (s_target_field) snprintf(s_target, sizeof s_target, "%s", lv_textarea_get_text(s_target_field));
    os_input_hide();
    s_editing = false;
    s_view = (view_t)(intptr_t)lv_event_get_user_data(e);
    snapshot_current();
    s_last_view = -1;
    body_build();
    os_haptic_click();
}

static const char *evidence_str(uint8_t e)
{
    if ((e & 3) == 3) return "ARP + ICMP";
    if ((e & 9) == 9) return "ARP + mDNS";
    if (e & 1) return "ARP";
    if (e & 8) return "mDNS";
    if (e & 2) return "ICMP";
    if (e & 4) return "TCP";
    return "—";
}

static void target_selected(lv_event_t *e)
{
    const char *ip = (const char *)lv_event_get_user_data(e);
    snprintf(s_target, sizeof s_target, "%s", ip);
    s_visible[NETSCAN_PING] = false;
    s_visible[NETSCAN_ROUTE] = false;
    s_visible[NETSCAN_PORTS] = false;
    s_selected = -1;
    for (unsigned i = 0; i < s_snap.host_count; ++i)
        if (strcmp(s_snap.hosts[i].ip, ip) == 0) { s_selected = (int)i; break; }
    s_last_view = -1;
    body_build();
}

static void tool_selected(lv_event_t *e)
{
    s_view = (view_t)(intptr_t)lv_event_get_user_data(e);
    s_editing = false;
    snapshot_current();
    s_last_view = -1;
    body_build();
}

static void detail_label(lv_obj_t *parent, const char *text, uint32_t color, bool big)
{
    lv_obj_t *l = label(parent, text, color, big);
    lv_obj_set_width(l, LV_PCT(100));
}

static void host_detail(lv_obj_t *parent)
{
    if (s_selected < 0 || (unsigned)s_selected >= s_snap.host_count) return;
    const netscan_host_t *h = &s_snap.hosts[s_selected];
    detail_label(parent, h->name[0] ? h->name : h->ip, 0xffffff, true);
    detail_label(parent, h->ip, 0x8a949e, false);
    char buf[96];
    if (h->has_mac) {
        snprintf(buf, sizeof buf, "MAC  %02X:%02X:%02X:%02X:%02X:%02X",
                 h->mac[0], h->mac[1], h->mac[2], h->mac[3], h->mac[4], h->mac[5]);
        detail_label(parent, buf, 0xffffff, false);
    }
    snprintf(buf, sizeof buf, "%s  %s", T(N_VENDOR), h->vendor[0] ? h->vendor : "—");
    detail_label(parent, buf, 0xffffff, false);
    snprintf(buf, sizeof buf, "%s  %s", T(N_REPLY), evidence_str(h->evidence));
    detail_label(parent, h->is_self ? T(N_SELF) : buf, 0xffffff, false);
    if (h->is_gateway) detail_label(parent, T(N_GATEWAY), 0x4c8dff, false);
    if (h->has_rtt) {
        snprintf(buf, sizeof buf, "RTT  %d ms", (int)h->rtt_ms);
        detail_label(parent, buf, 0xffffff, false);
    }
    lv_obj_t *actions = plain(parent);
    lv_obj_set_width(actions, LV_PCT(100));
    lv_obj_set_height(actions, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(actions, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(actions, 8, LV_PART_MAIN);
    button(actions, T(N_PING), tool_selected, (void *)(intptr_t)V_PING);
    button(actions, T(N_ROUTE), tool_selected, (void *)(intptr_t)V_ROUTE);
    button(actions, T(N_PORTS), tool_selected, (void *)(intptr_t)V_PORTS);
}

static void host_rows(lv_obj_t *parent)
{
    for (unsigned i = 0; i < s_snap.host_count; ++i) {
        netscan_host_t *h = &s_snap.hosts[i];
        lv_obj_t *row = plain(parent);
        lv_obj_set_width(row, LV_PCT(100));
        lv_obj_set_height(row, LV_SIZE_CONTENT);
        lv_obj_set_style_min_height(row, OS_ROW_MIN, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(row, 12, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(row, 8, LV_PART_MAIN);
        lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
        lv_obj_set_style_border_width(row, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(row, lv_color_hex(0x30363d), LV_PART_MAIN);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(row, target_selected, LV_EVENT_CLICKED, h->ip);
        if ((int)i == s_selected) {
            lv_obj_set_style_bg_color(row, lv_color_hex(0x1c2734), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(row, LV_OPA_COVER, LV_PART_MAIN);
        }
        label(row, h->name[0] ? h->name : h->ip, 0xffffff, true);
        char meta[128];
        char mac[22] = "";
        if (h->has_mac)
            snprintf(mac, sizeof mac, " · %02X:%02X:%02X:%02X:%02X:%02X",
                     h->mac[0], h->mac[1], h->mac[2], h->mac[3], h->mac[4], h->mac[5]);
        snprintf(meta, sizeof meta, "%s%s%s%s%s%s", h->name[0] ? h->ip : "",
                 h->name[0] ? " · " : "", h->is_self ? T(N_SELF) : evidence_str(h->evidence),
                 h->is_gateway ? " · " : "", h->is_gateway ? T(N_GATEWAY) : "", mac);
        lv_obj_t *m = label(row, meta, 0x8a949e, false);
        lv_label_set_long_mode(m, LV_LABEL_LONG_DOT);
        lv_obj_set_width(m, LV_PCT(100));
        if (h->vendor[0]) {
            lv_obj_t *vendor = label(row, h->vendor, 0x8a949e, false);
            lv_label_set_long_mode(vendor, LV_LABEL_LONG_DOT);
            lv_obj_set_width(vendor, LV_PCT(100));
        }
    }
}

static void lan_view(void)
{
    net_status_t net;
    svc_net_get(&net);
    if (s_selected >= 0 && ((unsigned)s_selected >= s_snap.host_count ||
        strcmp(s_snap.hosts[s_selected].ip, s_target) != 0)) s_selected = -1;
    char str[96];
    snprintf(str, sizeof str, "%s · %s / %s", net.backend == NET_BACKEND_ETH ? "Ethernet" : "Wi-Fi",
             net.ip, net.netmask);
    if (s_wide && s_snap.host_count) {
        /* The host list fills the viewport. Network controls live in the
         * independently scrolling detail pane instead of taking a row above
         * both columns. */
        lv_obj_remove_flag(s_body, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scroll_dir(s_body, LV_DIR_NONE);
        if (s_selected < 0) {
            s_selected = 0;
            snprintf(s_target, sizeof s_target, "%s", s_snap.hosts[0].ip);
        }
        lv_obj_t *split = plain(s_body);
        lv_obj_set_width(split, LV_PCT(100));
        lv_obj_set_flex_grow(split, 1);
        lv_obj_set_flex_flow(split, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(split, 20, LV_PART_MAIN);
        lv_obj_t *list = plain(split);
        lv_obj_set_width(list, LV_PCT(42));
        lv_obj_set_height(list, LV_PCT(100));
        lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scroll_dir(list, LV_DIR_VER);
        lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(list, 8, LV_PART_MAIN);
        s_host_list = list;
        char count[64];
        snprintf(count, sizeof count, "%u %s", s_snap.host_count, T(N_HOSTS));
        detail_label(list, count, 0x8a949e, false);
        host_rows(list);
        lv_obj_t *detail = plain(split);
        lv_obj_set_flex_grow(detail, 1);
        lv_obj_set_height(detail, LV_PCT(100));
        lv_obj_add_flag(detail, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scroll_dir(detail, LV_DIR_VER);
        lv_obj_set_flex_flow(detail, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(detail, 8, LV_PART_MAIN);
        s_detail_panel = detail;
        lv_obj_t *bar = plain(detail);
        lv_obj_set_width(bar, LV_PCT(100));
        lv_obj_set_height(bar, OS_ROW_MIN);
        lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_BETWEEN,
                              LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_t *network = label(bar, str, 0x8a949e, false);
        lv_label_set_long_mode(network, LV_LABEL_LONG_DOT);
        lv_obj_set_flex_grow(network, 1);
        if (s_snap.busy) button(bar, T(N_CANCEL), cancel_clicked, NULL);
        else button(bar, T(N_SCAN), start_clicked, (void *)(intptr_t)NETSCAN_SCAN);
        host_detail(detail);
        detail_label(detail, T(N_ARP_HINT), 0x8a949e, false);
    } else {
        label(s_body, str, 0x8a949e, false);
        lv_obj_t *bar = plain(s_body);
        lv_obj_set_width(bar, LV_PCT(100));
        lv_obj_set_height(bar, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_BETWEEN,
                              LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        snprintf(str, sizeof str, "%u %s", s_snap.host_count, T(N_HOSTS));
        label(bar, str, 0xffffff, false);
        if (s_snap.busy) button(bar, T(N_CANCEL), cancel_clicked, NULL);
        else button(bar, T(N_SCAN), start_clicked, (void *)(intptr_t)NETSCAN_SCAN);
        if (!s_snap.host_count) label(s_body, T(N_SCAN_HINT), 0x8a949e, false);
        if (s_selected >= 0 && (unsigned)s_selected < s_snap.host_count)
            host_detail(s_body);
        host_rows(s_body);
        label(s_body, T(N_ARP_HINT), 0x8a949e, false);
    }
}

static void services_view(void)
{
    if (s_snap.busy) button(s_body, T(N_CANCEL), cancel_clicked, NULL);
    else button(s_body, T(N_REFRESH), start_clicked, (void *)(intptr_t)NETSCAN_MDNS);
    if (!s_snap.service_count) label(s_body, T(N_NO_SERVICES), 0x8a949e, false);
    for (unsigned i = 0; i < s_snap.service_count; ++i) {
        const netscan_service_t *v = &s_snap.services[i];
        lv_obj_t *row = plain(s_body);
        lv_obj_set_width(row, LV_PCT(100));
        lv_obj_set_height(row, LV_SIZE_CONTENT);
        lv_obj_set_style_min_height(row, OS_ROW_MIN, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(row, 12, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(row, 10, LV_PART_MAIN);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_COLUMN);
        label(row, v->instance[0] ? v->instance : v->host, 0xffffff, true);
        char buf[160];
        snprintf(buf, sizeof buf, "%s · %s:%u", v->type, v->host,
                 (unsigned)v->port);
        lv_obj_t *l = label(row, buf, 0x8a949e, false);
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_obj_set_width(l, LV_PCT(100));
    }
}

static void target_edited(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_VALUE_CHANGED) s_editing = true;
    else if (code == LV_EVENT_DEFOCUSED) s_editing = false;
}

static void target_input(lv_obj_t *parent, bool inline_action)
{
    s_target_field = lv_textarea_create(parent);
    lv_textarea_set_one_line(s_target_field, true);
    lv_textarea_set_placeholder_text(s_target_field, T(N_TARGET));
    lv_textarea_set_text(s_target_field, s_target);
    if (inline_action) lv_obj_set_flex_grow(s_target_field, 1);
    else lv_obj_set_width(s_target_field, LV_PCT(100));
    lv_obj_set_height(s_target_field, OS_ROW_MIN);
    lv_obj_set_style_text_font(s_target_field, &aether_font_26, LV_PART_MAIN);
    lv_obj_add_event_cb(s_target_field, target_edited, LV_EVENT_ALL, NULL);
    os_input_bind(s_target_field);
}

static void target_controls(netscan_job_t job, int start_label)
{
    lv_obj_t *parent = s_body;
    if (s_wide) {
        parent = plain(s_body);
        lv_obj_set_width(parent, LV_PCT(100));
        lv_obj_set_height(parent, OS_ROW_MIN);
        lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(parent, LV_FLEX_ALIGN_START,
                              LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(parent, 12, LV_PART_MAIN);
    }
    target_input(parent, s_wide);
    lv_obj_t *action = s_snap.busy
        ? button(parent, T(N_CANCEL), cancel_clicked, NULL)
        : button(parent, T(start_label), start_clicked, (void *)(intptr_t)job);
    if (s_wide) lv_obj_set_width(action, 250);
}

static void ping_view(void)
{
    target_controls(NETSCAN_PING, N_START_PING);
    if (s_snap.job != NETSCAN_PING) return;
    char buf[160];
    if (s_snap.resolved[0] && strcmp(s_snap.target, s_snap.resolved) != 0)
        snprintf(buf, sizeof buf, "%s -> %s", s_snap.target, s_snap.resolved);
    else snprintf(buf, sizeof buf, "%s", s_snap.target);
    if (s_snap.sent) {
        size_t used = strlen(buf);
        snprintf(buf + used, sizeof buf - used, " · %u/%u", s_snap.received, s_snap.sent);
    }
    label(s_body, buf, 0xffffff, false);
    if (!s_snap.ping_count) return;
    int min_ms = INT_MAX, max_ms = 0, sum_ms = 0, samples = 0;
    for (unsigned i = 0; i < s_snap.ping_count; ++i) {
        int ms = s_snap.ping_ms[i];
        if (ms < 0) continue;
        if (ms < min_ms) min_ms = ms;
        if (ms > max_ms) max_ms = ms;
        sum_ms += ms;
        ++samples;
    }
    if (samples) {
        snprintf(buf, sizeof buf, "%s %d ms  ·  %s %d ms  ·  %s %d ms",
                 T(N_MIN), min_ms, T(N_AVG), (sum_ms + samples / 2) / samples,
                 T(N_MAX), max_ms);
        label(s_body, buf, 0x8a949e, false);
    }
    /* The axis uses the actual RTT range. A timeout has its own amber mark. */
    int axis_max = ((max_ms + 9) / 10) * 10;
    if (axis_max < 20) axis_max = 20;
    lv_obj_t *chart = plain(s_body);
    lv_obj_set_width(chart, LV_PCT(100));
    lv_obj_set_height(chart, 140);
    lv_obj_set_flex_flow(chart, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(chart, 8, LV_PART_MAIN);
    lv_obj_t *axis = plain(chart);
    lv_obj_set_width(axis, 74);
    lv_obj_set_height(axis, LV_PCT(100));
    lv_obj_set_flex_flow(axis, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(axis, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    snprintf(buf, sizeof buf, "%d ms", axis_max);
    label(axis, buf, 0x8a949e, false);
    snprintf(buf, sizeof buf, "%d", axis_max / 2);
    label(axis, buf, 0x8a949e, false);
    label(axis, "0", 0x8a949e, false);
    lv_obj_t *strip = plain(chart);
    lv_obj_set_flex_grow(strip, 1);
    lv_obj_set_height(strip, LV_PCT(100));
    lv_obj_set_flex_flow(strip, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(strip, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_column(strip, 3, LV_PART_MAIN);
    for (unsigned i = 0; i < s_snap.ping_count; ++i) {
        int ms = s_snap.ping_ms[i];
        lv_obj_t *mark = lv_obj_create(strip);
        lv_obj_set_flex_grow(mark, 1);
        lv_obj_set_height(mark, ms < 0 ? 8 : 4 + (ms * 130) / axis_max);
        lv_obj_set_style_bg_color(mark, lv_color_hex(ms < 0 ? 0xf0b849 : 0x4c8dff), LV_PART_MAIN);
        lv_obj_set_style_radius(mark, 2, LV_PART_MAIN);
        lv_obj_set_style_border_width(mark, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(mark, 0, LV_PART_MAIN);
        lv_obj_remove_flag(mark, LV_OBJ_FLAG_SCROLLABLE);
    }
    label(s_body, T(N_PING_HINT), 0x8a949e, false);
}

static void route_view(void)
{
    target_controls(NETSCAN_ROUTE, N_START_ROUTE);
    if (s_snap.job != NETSCAN_ROUTE) return;
    char buf[160];
    if (s_snap.resolved[0] && strcmp(s_snap.target, s_snap.resolved) != 0)
        snprintf(buf, sizeof buf, "%s -> %s", s_snap.target, s_snap.resolved);
    else snprintf(buf, sizeof buf, "%s", s_snap.target);
    label(s_body, buf, 0xffffff, false);
    for (unsigned i = 0; i < s_snap.hop_count; ++i) {
        const char *ip = s_snap.hops[i].ip;
        if (ip[0]) snprintf(buf, sizeof buf, "%u  %s  ·  %d ms", i + 1, ip,
                            (int)s_snap.hops[i].rtt_ms);
        else snprintf(buf, sizeof buf, "%u  *  %s", i + 1, T(N_TIMEOUT));
        label(s_body, buf, ip[0] ? 0xffffff : 0x8a949e, false);
    }
    label(s_body, T(N_ROUTE_HINT), 0x8a949e, false);
}

static void ports_view(void)
{
    target_controls(NETSCAN_PORTS, N_START_PORTS);
    if (s_snap.job != NETSCAN_PORTS) return;
    char buf[160];
    if (s_snap.resolved[0] && strcmp(s_snap.target, s_snap.resolved) != 0)
        snprintf(buf, sizeof buf, "%s -> %s", s_snap.target, s_snap.resolved);
    else snprintf(buf, sizeof buf, "%s", s_snap.target);
    label(s_body, buf, 0xffffff, false);
    for (unsigned i = 0; i < s_snap.port_count; ++i) {
        const netscan_port_t *p = &s_snap.ports[i];
        const char *state = p->state == NETSCAN_PORT_OPEN ? T(N_OPEN)
                          : p->state == NETSCAN_PORT_CLOSED ? T(N_CLOSED)
                          : p->state == NETSCAN_PORT_TIMEOUT ? T(N_TIMEOUT) : "—";
        snprintf(buf, sizeof buf, "%u/tcp  ·  %s", (unsigned)p->port, state);
        label(s_body, buf, p->state == NETSCAN_PORT_OPEN ? 0x3fb950 : 0x8a949e, false);
    }
    label(s_body, T(N_PORT_HINT), 0x8a949e, false);
}

static void status_update(void)
{
    if (!s_status) return;
    char buf[128];
    if (s_snap.resolving)
        snprintf(buf, sizeof buf, "%s", T(N_RESOLVING));
    else if (s_snap.busy && s_snap.total)
        snprintf(buf, sizeof buf, "%s  %u/%u", T(N_WORKING), s_snap.progress, s_snap.total);
    else if (s_snap.busy) snprintf(buf, sizeof buf, "%s", T(N_WORKING));
    else if (s_snap.error) {
        int key = s_snap.error == NETSCAN_ERROR_ADDRESS ? N_ERR_ADDRESS
                : s_snap.error == NETSCAN_ERROR_MDNS ? N_ERR_MDNS
                : s_snap.error == NETSCAN_ERROR_ICMP ? N_ERR_ICMP
                : s_snap.error == NETSCAN_ERROR_INTERFACE ? N_ERR_INTERFACE
                : s_snap.error == NETSCAN_ERROR_RESOURCE ? N_ERR_RESOURCE
                : N_ERR_RESOLVE;
        snprintf(buf, sizeof buf, "%s", T(key));
    }
    else if (s_busy_mask & ~(1u << view_job(s_view)))
        snprintf(buf, sizeof buf, "%s", T(N_BACKGROUND));
    else buf[0] = '\0';
    lv_label_set_text(s_status, buf);
}

static void body_build(void)
{
    if (!s_body) return;
    int32_t scroll = lv_obj_get_scroll_y(s_body);
    int32_t list_scroll = s_host_list ? lv_obj_get_scroll_y(s_host_list) : 0;
    int32_t detail_scroll = s_detail_panel ? lv_obj_get_scroll_y(s_detail_panel) : 0;
    s_target_field = NULL;
    s_host_list = s_detail_panel = NULL;
    lv_obj_clean(s_body);
    lv_obj_add_flag(s_body, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s_body, LV_DIR_VER);
    for (int i = 0; i < V_COUNT; ++i)
        lv_obj_set_style_bg_opa(s_tabs[i], i == s_view ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
    switch (s_view) {
    case V_LAN: lan_view(); break;
    case V_SERVICES: services_view(); break;
    case V_PING: ping_view(); break;
    case V_ROUTE: route_view(); break;
    case V_PORTS: ports_view(); break;
    default: break;
    }
    status_update();
    if (scroll > 0 && lv_obj_has_flag(s_body, LV_OBJ_FLAG_SCROLLABLE)) {
        lv_obj_update_layout(s_body);
        lv_obj_scroll_to_y(s_body, scroll, LV_ANIM_OFF);
    }
    if (s_host_list && list_scroll > 0) {
        lv_obj_update_layout(s_host_list);
        lv_obj_scroll_to_y(s_host_list, list_scroll, LV_ANIM_OFF);
    }
    if (s_detail_panel && detail_scroll > 0) {
        lv_obj_update_layout(s_detail_panel);
        lv_obj_scroll_to_y(s_detail_panel, detail_scroll, LV_ANIM_OFF);
    }
    s_last_progress = s_snap.progress;
    s_last_items = s_snap.host_count + s_snap.service_count + s_snap.ping_count +
                   s_snap.hop_count + s_snap.port_count;
    s_last_busy = s_snap.busy;
    s_last_resolving = s_snap.resolving;
    s_last_busy_mask = s_busy_mask;
    s_last_error = s_snap.error;
    s_last_view = s_view;
}

static void tick(lv_timer_t *timer)
{
    LV_UNUSED(timer);
    snapshot_current();
    s_busy_mask = svc_netscan_busy_mask();
    wake_sync(s_busy_mask);
    unsigned items = s_snap.host_count + s_snap.service_count + s_snap.ping_count +
                     s_snap.hop_count + s_snap.port_count;
    if (!s_body || lv_obj_is_scrolling(s_body) ||
        (s_host_list && lv_obj_is_scrolling(s_host_list)) ||
        (s_detail_panel && lv_obj_is_scrolling(s_detail_panel))) return;
    if (s_last_view == s_view && s_last_progress == s_snap.progress &&
        s_last_items == items && s_last_busy == s_snap.busy &&
        s_last_resolving == s_snap.resolving &&
        s_last_error == s_snap.error && s_last_busy_mask == s_busy_mask) return;
    if (s_editing) { status_update(); return; }
    body_build();
}

static void build_face(void)
{
    lv_obj_set_flex_flow(s_root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(s_root, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_root, 0, LV_PART_MAIN);
    lv_obj_t *bar = plain(s_root);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, OS_ROW_MIN);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    static const int tab_names[] = {N_LAN, N_SERVICES, N_PING, N_ROUTE, N_PORTS};
    for (int i = 0; i < V_COUNT; ++i) {
        lv_obj_t *b = lv_button_create(bar);
        lv_obj_set_height(b, OS_ROW_MIN);
        lv_obj_set_flex_grow(b, 1);
        lv_obj_set_style_radius(b, 0, LV_PART_MAIN);
        lv_obj_set_style_bg_color(b, lv_color_hex(0x1f6feb), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(b, 2, LV_PART_MAIN);
        lv_obj_add_event_cb(b, tab_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *l = label(b, T(tab_names[i]), 0xffffff, false);
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_obj_set_width(l, LV_PCT(100));
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_obj_center(l);
        s_tabs[i] = b;
    }
    s_status = label(s_root, "", 0x8a949e, false);
    lv_obj_set_width(s_status, LV_PCT(100));
    lv_obj_set_style_pad_hor(s_status, 12, LV_PART_MAIN);
    s_body = lv_obj_create(s_root);
    lv_obj_set_width(s_body, LV_PCT(100));
    lv_obj_set_flex_grow(s_body, 1);
    lv_obj_set_style_bg_opa(s_body, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_body, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_body, 12, LV_PART_MAIN);
    os_corner_list_end(s_body, 12);
    lv_obj_set_style_pad_row(s_body, 10, LV_PART_MAIN);
    lv_obj_set_scroll_dir(s_body, LV_DIR_VER);
    lv_obj_set_flex_flow(s_body, LV_FLEX_FLOW_COLUMN);
    body_build();
}

static void resized(lv_event_t *e)
{
    LV_UNUSED(e);
    bool wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    if (wide == s_wide || !s_root) return;
    s_wide = wide;
    if (s_target_field) snprintf(s_target, sizeof s_target, "%s", lv_textarea_get_text(s_target_field));
    lv_obj_clean(s_root);
    s_body = s_status = s_target_field = s_host_list = s_detail_panel = NULL;
    build_face();
}

static void on_create(lv_obj_t *root)
{
    s_root = root;
    s_view = V_LAN;
    s_selected = -1;
    s_target[0] = '\0';
    memset(s_visible, 0, sizeof s_visible);
    s_last_view = -1;
    s_editing = false;
    s_wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    snapshot_current();
    s_busy_mask = svc_netscan_busy_mask();
    wake_sync(s_busy_mask);
    build_face();
    lv_obj_add_event_cb(root, resized, LV_EVENT_SIZE_CHANGED, NULL);
    s_timer = lv_timer_create(tick, 500, NULL);
}

static void on_destroy(void)
{
    os_input_hide();
    s_editing = false;
    if (s_timer) { lv_timer_delete(s_timer); s_timer = NULL; }
    for (int job = NETSCAN_SCAN; job <= NETSCAN_PORTS; ++job)
        svc_netscan_cancel((netscan_job_t)job);
    wake_sync(0);
    s_root = s_body = s_status = s_target_field = s_host_list = s_detail_panel = NULL;
}

static const os_app_t APP = {
    .id = "net", .name = app_name, .icon = AETHER_SYM_ETHERNET,
    .color = 0x4c8dff, .needs_internet = true,
    .on_create = on_create, .on_destroy = on_destroy,
};
void app_net_register(void) { os_app_register(&APP); }
