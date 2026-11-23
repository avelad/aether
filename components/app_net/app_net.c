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
#include "os_ui.h"
#include "svc_net.h"
#include "svc_netscan.h"

#include "app_net_i18n_N.inc"

static const char *T(int id)
{
    const char *s = N_STR[os_i18n_lang()][id];
    return s ? s : N_STR[OS_LANG_EN][id];
}
static const char *app_name(void)
{
    return T(N_NAME);
}

typedef enum {
    V_LAN,
    V_SERVICES,
    V_PING,
    V_ROUTE,
    V_PORTS,
    V_COUNT
} view_t;
static view_t s_view;
static lv_obj_t *s_root, *s_body, *s_status, *s_target_field;
static lv_obj_t *s_host_list, *s_detail_panel;
static lv_obj_t *s_detail_root, *s_results;
static netscan_host_t s_detail_host;
static int32_t s_view_scroll[V_COUNT];
static view_t s_built_view = V_LAN;
static lv_obj_t *s_tabs[V_COUNT];
static lv_timer_t *s_timer;
static EXT_RAM_BSS_ATTR netscan_snapshot_t s_snap;
static char s_target[96] = "";
static char s_detail_ip[sizeof s_target];
static int s_selected = -1;
static unsigned s_last_progress, s_last_items;
static bool s_last_busy;
static uint32_t s_busy_mask, s_last_busy_mask;
static uint32_t s_last_hosts_hash;
static bool s_last_resolving;
static netscan_error_t s_last_error;
static int s_last_view = -1;
static bool s_wide;
static bool s_wake_held, s_editing;
static bool s_visible[NETSCAN_PORTS + 1];

static netscan_job_t view_job(view_t view)
{
    static const netscan_job_t jobs[V_COUNT] = {
        NETSCAN_SCAN, NETSCAN_MDNS, NETSCAN_PING, NETSCAN_ROUTE, NETSCAN_PORTS};
    return jobs[view];
}

/* Results belong to this opening of the app and, for diagnostics, to the
 * target currently shown in the input. Workers may finish after a tab change
 * or after Home, so keep their busy state but never draw an older result. */
static void snapshot_current(void)
{
    netscan_job_t job = view_job(s_view);
    svc_netscan_snapshot(job, &s_snap);
    if (!s_visible[job] || (job >= NETSCAN_PING && strcmp(s_snap.target, s_target) != 0)) {
        bool busy = s_snap.busy;
        memset(&s_snap, 0, sizeof s_snap);
        s_snap.busy = busy;
    }
}

static void wake_sync(uint32_t busy_mask)
{
    bool want = busy_mask != 0;
    if (want == s_wake_held) {
        return;
    }
    s_wake_held = want;
    if (want) {
        os_power_wake_lock();
    } else {
        os_power_wake_unlock();
    }
}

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

static lv_obj_t *label(lv_obj_t *parent, const char *str, uint32_t color, bool big)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, str);
    lv_obj_set_style_text_color(l, lv_color_hex(color), LV_PART_MAIN);
    lv_obj_set_style_text_font(l, big ? &aether_font_26 : &aether_font_20, LV_PART_MAIN);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    if (parent == s_body) {
        lv_obj_set_width(l, LV_PCT(100));
    }
    return l;
}

/* A 64 px face inside an 88 px button: the drawing stays light without
 * reducing the only touch route to an action below the physical floor. */
static lv_obj_t *button(lv_obj_t *parent, const char *text, lv_event_cb_t cb, void *arg)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_height(b, OS_TOUCH_FLOOR);
    lv_obj_set_style_min_width(b, OS_TOUCH_FLOOR, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(b, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, arg);
    lv_obj_t *face = plain(b);
    lv_obj_set_width(face, LV_PCT(100));
    lv_obj_set_height(face, OS_CHIP_H);
    lv_obj_set_style_radius(face, 10, LV_PART_MAIN);
    lv_obj_set_style_bg_color(face, lv_color_hex(0x1f6feb), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(face, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_center(face);
    lv_obj_t *l = label(face, text, 0xffffff, false);
    lv_obj_center(l);
    return b;
}

static void body_build(void);
static void detail_create(lv_obj_t *root);
static void detail_destroy(void);

static void start_job(netscan_job_t job)
{
    if (s_target_field && job != NETSCAN_SCAN && job != NETSCAN_MDNS) {
        snprintf(s_target, sizeof s_target, "%s", lv_textarea_get_text(s_target_field));
        os_input_hide();
    }
    s_editing = false;
    bool started = svc_netscan_start(job, s_target);
    if (started) {
        s_visible[job] = true;
        os_haptic_click();
    } else {
        svc_netscan_snapshot(job, &s_snap);
        if (s_snap.error == NETSCAN_ERROR_RESOURCE) {
            s_visible[job] = true;
        }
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
    if (s_target_field) {
        snprintf(s_target, sizeof s_target, "%s", lv_textarea_get_text(s_target_field));
    }
    os_input_hide();
    s_editing = false;
    s_view = (view_t)(intptr_t)lv_event_get_user_data(e);
    snapshot_current();
    s_last_view = -1;
    body_build();
    os_haptic_click();
}

static const char *evidence_str(uint8_t evidence)
{
    /* One UI owner; lv_label_set_text copies this bounded summary immediately. */
    static char text[64];
    static const struct {
        uint8_t bit;
        const char *name;
    } kinds[] = {{1, "ARP"}, {2, "ICMP"}, {4, "TCP"}, {8, "mDNS"}, {16, "NetBIOS"}, {32, "SSDP"}};
    text[0] = 0;
    for (unsigned i = 0; i < sizeof kinds / sizeof kinds[0]; ++i) {
        if (!(evidence & kinds[i].bit)) {
            continue;
        }
        if (text[0]) {
            strcat(text, " + ");
        }
        strcat(text, kinds[i].name);
    }
    return text[0] ? text : "—";
}

static void target_selected(lv_event_t *e)
{
    const char *ip = (const char *)lv_event_get_user_data(e);
    snprintf(s_target, sizeof s_target, "%s", ip);
    s_visible[NETSCAN_PING] = false;
    s_visible[NETSCAN_ROUTE] = false;
    s_visible[NETSCAN_PORTS] = false;
    s_selected = -1;
    for (unsigned i = 0; i < s_snap.host_count; ++i) {
        if (strcmp(s_snap.hosts[i].ip, ip) == 0) {
            s_selected = (int)i;
            break;
        }
    }
    if (s_selected < 0) {
        body_build();
        return;
    }
    s_detail_host = s_snap.hosts[s_selected];
    s_last_view = -1;
    body_build();
    if (!s_wide) {
        const os_view_t detail = {.on_create = detail_create, .on_destroy = detail_destroy};
        os_view_push(&detail);
    }
}

static void tool_selected(lv_event_t *e)
{
    view_t next = (view_t)(intptr_t)lv_event_get_user_data(e);
    if (s_detail_root) {
        os_view_pop();
    }
    s_view = next;
    /* The LAN action already chooses both the target and the operation. */
    s_target_field = NULL;
    start_job(view_job(next));
}

static void detail_label(lv_obj_t *parent, const char *text, uint32_t color, bool big)
{
    lv_obj_t *l = label(parent, text, color, big);
    lv_obj_set_width(l, LV_PCT(100));
}

/* Every flex column has an explicit width: long names must never give the
 * detail pane an intrinsic width larger than its share of the viewport. */
static lv_obj_t *column(lv_obj_t *parent, int32_t height, bool scroll)
{
    lv_obj_t *o = plain(parent);
    lv_obj_set_width(o, LV_PCT(100));
    lv_obj_set_height(o, height);
    lv_obj_set_flex_flow(o, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(o, 12, LV_PART_MAIN);
    lv_obj_set_scrollable(o, scroll);
    /* LVGL starts a drag only on a hit-testable object. Keep passive rows
     * transparent to input, but let their scrolling viewport receive it. */
    lv_obj_set_clickable(o, scroll);
    if (scroll) {
        lv_obj_set_scroll_dir(o, LV_DIR_VER);
    }
    return o;
}

static void help_create(lv_obj_t *root)
{
    lv_obj_t *content = column(root, LV_PCT(100), true);
    lv_obj_set_style_pad_all(content, 24, LV_PART_MAIN);
    int title_id;
    if (s_view == V_LAN) {
        title_id = N_LAN;
    } else if (s_view == V_PING) {
        title_id = N_PING;
    } else if (s_view == V_ROUTE) {
        title_id = N_ROUTE;
    } else if (s_view == V_SERVICES) {
        title_id = N_SERVICES;
    } else {
        title_id = N_PORTS;
    }
    detail_label(content, T(title_id), 0xffffff, true);
    if (s_view == V_LAN) {
        net_status_t net;
        svc_net_get(&net);
        char buf[128];
        snprintf(buf, sizeof buf, "%s · %s / %s", net.backend == NET_BACKEND_ETH ? "Ethernet" : "Wi-Fi",
            net.ip, net.netmask);
        detail_label(content, buf, 0xa8b4bf, true);
        detail_label(content, T(N_SCAN_HINT), 0xffffff, true);
    }
    int hint;
    if (s_view == V_LAN) {
        hint = N_ARP_HINT;
    } else if (s_view == V_PING) {
        hint = N_PING_HINT;
    } else if (s_view == V_ROUTE) {
        hint = N_ROUTE_HINT;
    } else if (s_view == V_SERVICES) {
        hint = N_SERVICES_HINT;
    } else {
        hint = N_PORT_HINT;
    }
    detail_label(content, T(hint), 0xa8b4bf, true);
}

static void help_clicked(lv_event_t *e)
{
    LV_UNUSED(e);
    const os_view_t help = {.on_create = help_create};
    os_view_push(&help);
}

static void host_actions(lv_obj_t *parent)
{
    lv_obj_t *actions = plain(parent);
    lv_obj_set_width(actions, LV_PCT(100));
    lv_obj_set_height(actions, OS_TOUCH_FLOOR);
    lv_obj_set_flex_flow(actions, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(actions, OS_TOUCH_GAP, LV_PART_MAIN);
    const int keys[] = {N_PING, N_ROUTE, N_PORTS};
    for (int i = 0; i < 3; ++i) {
        lv_obj_t *b = button(actions, T(keys[i]), tool_selected, (void *)(intptr_t)(V_PING + i));
        lv_obj_set_width(b, 0);
        lv_obj_set_flex_grow(b, 1);
    }
}

static void property(lv_obj_t *parent, const char *key, const char *value)
{
    lv_obj_t *row = plain(parent);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, 16, LV_PART_MAIN);
    lv_obj_t *k = label(row, key, 0xa8b4bf, false);
    lv_obj_set_width(k, LV_PCT(30));
    lv_obj_t *v = label(row, value, 0xffffff, !s_wide);
    lv_obj_set_width(v, 0);
    lv_obj_set_flex_grow(v, 1);
}

static void host_detail(lv_obj_t *parent, const netscan_host_t *h)
{
    bool named = h->name[0] && strcmp(h->name, h->ip) != 0;
    const char *role;
    if (h->is_self) {
        role = T(N_SELF);
    } else if (h->is_gateway) {
        role = T(N_GATEWAY);
    } else {
        role = "";
    }
    lv_obj_t *title = label(parent, named ? h->name : h->ip, 0xffffff, true);
    lv_obj_set_width(title, LV_PCT(100));
    lv_obj_set_height(title, lv_font_get_line_height(&aether_font_26));
    os_ui_label_scroll_circular(title);
    char buf[96];
    if (named || role[0]) {
        snprintf(buf, sizeof buf, "%s%s%s", named ? h->ip : "", named && role[0] ? " · " : "", role);
        detail_label(parent, buf, role[0] ? 0x70a8ff : 0xa8b4bf, !s_wide);
    }
    if (h->has_mac) {
        snprintf(buf, sizeof buf, "%02X:%02X:%02X:%02X:%02X:%02X", h->mac[0], h->mac[1], h->mac[2], h->mac[3],
            h->mac[4], h->mac[5]);
        property(parent, "MAC", buf);
    }
    if (h->name_source != NETSCAN_NAME_NONE) {
        const char *source;
        if (h->name_source == NETSCAN_NAME_DNS) {
            source = "DNS";
        } else if (h->name_source == NETSCAN_NAME_MDNS) {
            source = "mDNS";
        } else {
            source = "NetBIOS";
        }
        property(parent, T(N_NAME_SOURCE), source);
    }
    if (h->friendly[0]) {
        property(parent, T(N_FRIENDLY), h->friendly);
    }
    if (h->manufacturer[0]) {
        property(parent, T(N_MANUFACTURER), h->manufacturer);
    }
    if (h->model[0]) {
        property(parent, T(N_MODEL), h->model);
    }
    if (h->vendor[0]) {
        property(parent, T(N_VENDOR), h->vendor);
    }
    property(parent, T(N_REPLY), evidence_str(h->evidence));
    if (h->has_rtt) {
        snprintf(buf, sizeof buf, "%d ms", (int)h->rtt_ms);
        property(parent, "RTT", buf);
    }
}

static void detail_create(lv_obj_t *root)
{
    s_detail_root = root;
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 16, LV_PART_MAIN);
    lv_obj_t *content = column(root, 0, true);
    lv_obj_set_flex_grow(content, 1);
    host_detail(content, &s_detail_host);
    host_actions(root);
}

static void detail_destroy(void)
{
    s_detail_root = NULL;
}

static void host_rows(lv_obj_t *parent)
{
    for (unsigned i = 0; i < s_snap.host_count; ++i) {
        netscan_host_t *h = &s_snap.hosts[i];
        lv_obj_t *row = column(parent, OS_ROW_MIN, false);
        lv_obj_set_style_pad_hor(row, 12, LV_PART_MAIN);
        lv_obj_set_style_pad_row(row, 6, LV_PART_MAIN);
        lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
        lv_obj_set_style_border_width(row, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(row, lv_color_hex(0x283641), LV_PART_MAIN);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
        lv_obj_set_clickable(row, true);
        lv_obj_add_event_cb(row, target_selected, LV_EVENT_CLICKED, h->ip);
        if ((int)i == s_selected) {
            lv_obj_set_style_bg_color(row, lv_color_hex(0x1c2c3c), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(row, LV_OPA_COVER, LV_PART_MAIN);
        }
        bool named = h->name[0] && strcmp(h->name, h->ip) != 0;
        lv_obj_t *name = label(row, named ? h->name : h->ip, 0xffffff, true);
        lv_obj_set_width(name, LV_PCT(100));
        lv_obj_set_height(name, lv_font_get_line_height(&aether_font_26));
        os_ui_label_scroll_circular(name);
        if (!named && !h->is_gateway && !h->is_self) {
            continue;
        }
        lv_obj_t *meta = plain(row);
        lv_obj_set_width(meta, LV_PCT(100));
        lv_obj_set_height(meta, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(meta, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(meta, 12, LV_PART_MAIN);
        if (named) {
            lv_obj_t *ip = label(meta, h->ip, 0xa8b4bf, true);
            lv_obj_set_width(ip, 0);
            lv_obj_set_flex_grow(ip, 1);
        } else {
            lv_obj_set_flex_align(meta, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        }
        if (h->is_gateway || h->is_self) {
            lv_obj_t *badge = label(meta, T(h->is_self ? N_SELF : N_GATEWAY), 0x70a8ff, false);
            lv_obj_set_style_max_width(badge, LV_PCT(52), LV_PART_MAIN);
            lv_label_set_long_mode(badge, LV_LABEL_LONG_MODE_DOTS);
        }
    }
}

static void lan_view(void)
{
    net_status_t net;
    svc_net_get(&net);
    if (s_selected >= 0 &&
        ((unsigned)s_selected >= s_snap.host_count || strcmp(s_snap.hosts[s_selected].ip, s_target) != 0)) {
        s_selected = -1;
    }
    lv_obj_set_scrollable(s_body, false);
    lv_obj_set_scroll_dir(s_body, LV_DIR_NONE);
    lv_obj_t *bar = plain(s_body);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, OS_TOUCH_FLOOR);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(bar, 12, LV_PART_MAIN);
    lv_obj_t *summary = column(bar, LV_SIZE_CONTENT, false);
    lv_obj_set_width(summary, 0);
    lv_obj_set_flex_grow(summary, 1);
    lv_obj_set_style_pad_row(summary, 4, LV_PART_MAIN);
    char buf[128];
    snprintf(buf, sizeof buf, "%u %s", s_snap.host_count, T(N_HOSTS));
    detail_label(summary, buf, 0xffffff, true);
    snprintf(buf, sizeof buf, "%s · %s", net.backend == NET_BACKEND_ETH ? "Ethernet" : "Wi-Fi", net.ip);
    detail_label(summary, buf, 0xa8b4bf, false);
    lv_obj_t *scan = s_snap.busy ? button(bar, T(N_CANCEL), cancel_clicked, NULL)
                                 : button(bar, T(N_SCAN), start_clicked, (void *)(intptr_t)NETSCAN_SCAN);
    lv_obj_set_width(scan, s_wide ? 180 : 164);
    lv_obj_t *help = button(bar, "i", help_clicked, NULL);
    lv_obj_set_width(help, OS_ROW_MIN);
    lv_obj_set_style_bg_color(lv_obj_get_child(help, 0), lv_color_hex(0x1c2c3c), LV_PART_MAIN);

    lv_obj_t *split = plain(s_body);
    lv_obj_set_width(split, LV_PCT(100));
    lv_obj_set_height(split, 0);
    lv_obj_set_flex_grow(split, 1);
    lv_obj_set_flex_flow(split, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(split, 20, LV_PART_MAIN);
    lv_obj_t *list = column(split, LV_PCT(100), true);
    lv_obj_set_width(list, LV_PCT(s_wide && s_snap.host_count ? 42 : 100));
    lv_obj_set_style_pad_row(list, 8, LV_PART_MAIN);
    s_host_list = list;
    if (!s_snap.host_count) {
        detail_label(list, T(N_SCAN_HINT), 0xa8b4bf, true);
    }
    host_rows(list);
    if (!s_wide || !s_snap.host_count) {
        return;
    }
    if (s_selected < 0) {
        s_selected = 0;
        snprintf(s_target, sizeof s_target, "%s", s_snap.hosts[0].ip);
        /* Highlight the initial selection on the next explicit rebuild. */
        lv_obj_t *first = lv_obj_get_child(list, 0);
        if (first) {
            lv_obj_set_style_bg_color(first, lv_color_hex(0x1c2c3c), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(first, LV_OPA_COVER, LV_PART_MAIN);
        }
    }
    lv_obj_t *detail = column(split, LV_PCT(100), false);
    lv_obj_set_width(detail, 0);
    lv_obj_set_flex_grow(detail, 1);
    lv_obj_t *content = column(detail, 0, true);
    lv_obj_set_flex_grow(content, 1);
    s_detail_panel = content;
    lv_obj_set_style_pad_row(content, 6, LV_PART_MAIN);
    host_detail(content, &s_snap.hosts[s_selected]);
    host_actions(detail);
}

static lv_obj_t *result_area(void)
{
    lv_obj_t *results = column(s_body, 0, true);
    lv_obj_set_flex_grow(results, 1);
    lv_obj_set_style_pad_row(results, 12, LV_PART_MAIN);
    os_corner_list_end(results, 12);
    s_results = results;
    return results;
}

static void services_view(void)
{
    lv_obj_set_scrollable(s_body, false);
    lv_obj_t *bar = plain(s_body);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, OS_TOUCH_FLOOR);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(bar, 16, LV_PART_MAIN);
    lv_obj_t *action = s_snap.busy ? button(bar, T(N_CANCEL), cancel_clicked, NULL)
                                   : button(bar, T(N_REFRESH), start_clicked, (void *)(intptr_t)NETSCAN_MDNS);
    lv_obj_set_width(action, 0);
    lv_obj_set_flex_grow(action, 1);
    lv_obj_t *results = result_area();
    if (s_snap.services_truncated) {
        detail_label(results, T(N_SERVICE_LIMIT), 0xffb74d, false);
    }
    if (!s_snap.service_count) {
        detail_label(results, T(N_NO_SERVICES), 0xa8b4bf, true);
    }
    for (unsigned i = 0; i < s_snap.service_count; ++i) {
        const netscan_service_t *v = &s_snap.services[i];
        lv_obj_t *row = column(results, LV_SIZE_CONTENT, false);
        lv_obj_set_style_min_height(row, OS_ROW_MIN, LV_PART_MAIN);
        lv_obj_set_style_pad_all(row, 12, LV_PART_MAIN);
        lv_obj_set_style_pad_row(row, 6, LV_PART_MAIN);
        lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
        lv_obj_set_style_border_width(row, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(row, lv_color_hex(0x283641), LV_PART_MAIN);
        detail_label(row, v->instance[0] ? v->instance : v->host, 0xffffff, true);
        char buf[256];
        const char *type = v->type;
        if (v->source == NETSCAN_SERVICE_SSDP && strstr(type, ":device:")) {
            type = strstr(type, ":device:") + 8;
        }
        snprintf(buf, sizeof buf, "%s · %s", v->source == NETSCAN_SERVICE_SSDP ? "SSDP" : "mDNS", type);
        detail_label(row, buf, 0xa8b4bf, false);
        if (v->port) {
            snprintf(buf, sizeof buf, "%s:%u", v->host[0] ? v->host : v->ip, (unsigned)v->port);
        } else {
            snprintf(buf, sizeof buf, "%s", v->host[0] ? v->host : v->ip);
        }
        detail_label(row, buf, 0xa8b4bf, false);
        if (v->manufacturer[0] || v->model[0]) {
            snprintf(buf, sizeof buf, "%s%s%s", v->manufacturer,
                v->manufacturer[0] && v->model[0] ? " · " : "", v->model);
            detail_label(row, buf, 0xa8b4bf, false);
        }
    }
}

static void target_edited(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_VALUE_CHANGED) {
        s_editing = true;
    } else if (code == LV_EVENT_DEFOCUSED) {
        s_editing = false;
    }
}

static void target_input(lv_obj_t *parent, bool inline_action)
{
    s_target_field = lv_textarea_create(parent);
    lv_textarea_set_one_line(s_target_field, true);
    lv_textarea_set_placeholder_text(s_target_field, T(N_TARGET));
    lv_textarea_set_text(s_target_field, s_target);
    if (inline_action) {
        lv_obj_set_flex_grow(s_target_field, 1);
    } else {
        lv_obj_set_width(s_target_field, LV_PCT(100));
    }
    lv_obj_set_height(s_target_field, OS_TOUCH_FLOOR);
    lv_obj_set_style_text_font(s_target_field, &aether_font_26, LV_PART_MAIN);
    lv_obj_add_event_cb(s_target_field, target_edited, LV_EVENT_ALL, NULL);
    os_input_bind(s_target_field);
}

static void target_controls(netscan_job_t job, int start_label)
{
    lv_obj_set_scrollable(s_body, false);
    lv_obj_t *controls = column(s_body, s_wide ? OS_TOUCH_FLOOR : OS_TOUCH_FLOOR * 2 + 12, false);
    lv_obj_t *parent = controls;
    if (s_wide) {
        lv_obj_set_flex_flow(controls, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(controls, 16, LV_PART_MAIN);
        target_input(controls, true);
    } else {
        target_input(controls, false);
        parent = plain(controls);
        lv_obj_set_width(parent, LV_PCT(100));
        lv_obj_set_height(parent, OS_TOUCH_FLOOR);
        lv_obj_set_flex_flow(parent, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(parent, 16, LV_PART_MAIN);
    }
    lv_obj_t *action = s_snap.busy ? button(parent, T(N_CANCEL), cancel_clicked, NULL)
                                   : button(parent, T(start_label), start_clicked, (void *)(intptr_t)job);
    lv_obj_set_width(action, s_wide ? 250 : 0);
    if (!s_wide) {
        lv_obj_set_flex_grow(action, 1);
    }
    lv_obj_t *info = button(parent, "i", help_clicked, NULL);
    lv_obj_set_width(info, OS_TOUCH_FLOOR);
    lv_obj_set_style_bg_color(lv_obj_get_child(info, 0), lv_color_hex(0x1c2c3c), LV_PART_MAIN);
}

static void result_target(lv_obj_t *parent)
{
    char buf[160];
    if (s_snap.resolved[0] && strcmp(s_snap.target, s_snap.resolved) != 0) {
        snprintf(buf, sizeof buf, "%s → %s", s_snap.target, s_snap.resolved);
    } else {
        return; /* The input already identifies an unchanged destination. */
    }
    detail_label(parent, buf, 0xa8b4bf, false);
}

static void metric(lv_obj_t *parent, const char *key, const char *value, uint32_t color)
{
    lv_obj_t *card = column(parent, LV_SIZE_CONTENT, false);
    if (s_wide) {
        lv_obj_set_flex_flow(card, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(card, 16, LV_PART_MAIN);
        lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    }
    lv_obj_set_width(card, 0);
    lv_obj_set_flex_grow(card, 1);
    lv_obj_set_style_pad_all(card, 12, LV_PART_MAIN);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x111c26), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(card, 10, LV_PART_MAIN);
    lv_obj_t *k = label(card, key, 0xa8b4bf, false);
    lv_obj_set_width(k, s_wide ? 0 : LV_PCT(100));
    if (s_wide) {
        lv_obj_set_flex_grow(k, 1);
    }
    lv_obj_t *v = label(card, value, color, true);
    lv_obj_set_style_text_font(v, &aether_font_32, LV_PART_MAIN);
    if (!s_wide) {
        lv_obj_set_width(v, LV_PCT(100));
    }
}

static void ping_view(void)
{
    target_controls(NETSCAN_PING, N_START_PING);
    lv_obj_t *results = result_area();
    if (s_snap.job != NETSCAN_PING) {
        return;
    }
    char buf[160];
    result_target(results);
    if (!s_snap.ping_count) {
        return;
    }
    int min_ms = INT_MAX;
    int max_ms = 0;
    int sum_ms = 0;
    int samples = 0;
    for (unsigned i = 0; i < s_snap.ping_count; ++i) {
        int ms = s_snap.ping_ms[i];
        if (ms < 0) {
            continue;
        }
        if (ms < min_ms) {
            min_ms = ms;
        }
        if (ms > max_ms) {
            max_ms = ms;
        }
        sum_ms += ms;
        ++samples;
    }
    lv_obj_t *metrics = plain(results);
    lv_obj_set_width(metrics, LV_PCT(100));
    lv_obj_set_height(metrics, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(metrics, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(metrics, 16, LV_PART_MAIN);
    if (samples) {
        snprintf(buf, sizeof buf, "%d ms", (sum_ms + samples / 2) / samples);
    } else {
        snprintf(buf, sizeof buf, "—");
    }
    metric(metrics, T(N_AVG), buf, 0xffffff);
    unsigned lost = s_snap.sent > s_snap.received ? s_snap.sent - s_snap.received : 0;
    snprintf(buf, sizeof buf, "%u%%", s_snap.sent ? (lost * 100 + s_snap.sent / 2) / s_snap.sent : 0);
    metric(metrics, T(N_LOSS), buf, lost ? 0xf0b849 : 0x3fb950);
    if (samples) {
        snprintf(buf, sizeof buf, "%s %d ms · %s %d ms · %u/%u", T(N_MIN), min_ms, T(N_MAX), max_ms,
            s_snap.received, s_snap.sent);
        detail_label(results, buf, 0xa8b4bf, false);
    }
    /* The axis uses the actual RTT range. A timeout has its own amber mark. */
    int axis_max = ((max_ms + 9) / 10) * 10;
    if (axis_max < 20) {
        axis_max = 20;
    }
    lv_obj_t *chart = plain(results);
    lv_obj_set_width(chart, LV_PCT(100));
    lv_obj_set_height(chart, s_wide ? 110 : 140);
    lv_obj_set_flex_flow(chart, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(chart, 8, LV_PART_MAIN);
    lv_obj_t *axis = plain(chart);
    lv_obj_set_width(axis, 74);
    lv_obj_set_height(axis, LV_PCT(100));
    lv_obj_set_flex_flow(axis, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(axis, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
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
        lv_obj_set_height(mark, ms < 0 ? 8 : 4 + (ms * (s_wide ? 100 : 130)) / axis_max);
        lv_obj_set_style_bg_color(mark, lv_color_hex(ms < 0 ? 0xf0b849 : 0x4c8dff), LV_PART_MAIN);
        lv_obj_set_style_radius(mark, 2, LV_PART_MAIN);
        lv_obj_set_style_border_width(mark, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(mark, 0, LV_PART_MAIN);
        lv_obj_set_scrollable(mark, false);
    }
}

static lv_obj_t *table_row(lv_obj_t *parent)
{
    lv_obj_t *row = plain(parent);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(row, 52, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(row, 10, LV_PART_MAIN);
    lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(row, lv_color_hex(0x283641), LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, 12, LV_PART_MAIN);
    return row;
}

static void route_view(void)
{
    target_controls(NETSCAN_ROUTE, N_START_ROUTE);
    lv_obj_t *results = result_area();
    if (s_snap.job != NETSCAN_ROUTE) {
        return;
    }
    result_target(results);
    char buf[96];
    for (unsigned i = 0; i < s_snap.hop_count; ++i) {
        const char *ip = s_snap.hops[i].ip;
        lv_obj_t *row = table_row(results);
        snprintf(buf, sizeof buf, "%u", i + 1);
        lv_obj_t *number = label(row, buf, 0xa8b4bf, true);
        lv_obj_set_width(number, 44);
        lv_obj_t *address = label(row, ip[0] ? ip : T(N_TIMEOUT), ip[0] ? 0xffffff : 0xf0b849, true);
        lv_obj_set_width(address, 0);
        lv_obj_set_flex_grow(address, 1);
        if (ip[0]) {
            snprintf(buf, sizeof buf, "%d ms", (int)s_snap.hops[i].rtt_ms);
        } else {
            snprintf(buf, sizeof buf, "—");
        }
        lv_obj_t *rtt = label(row, buf, 0xa8b4bf, true);
        lv_obj_set_width(rtt, 100);
        lv_obj_set_style_text_align(rtt, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    }
}

static void ports_view(void)
{
    target_controls(NETSCAN_PORTS, N_START_PORTS);
    lv_obj_t *results = result_area();
    if (s_snap.job != NETSCAN_PORTS) {
        return;
    }
    result_target(results);
    char buf[96];
    for (unsigned i = 0; i < s_snap.port_count; ++i) {
        const netscan_port_t *p = &s_snap.ports[i];
        const char *state;
        if (p->state == NETSCAN_PORT_OPEN) {
            state = T(N_OPEN);
        } else if (p->state == NETSCAN_PORT_CLOSED) {
            state = T(N_CLOSED);
        } else if (p->state == NETSCAN_PORT_TIMEOUT) {
            state = T(N_TIMEOUT);
        } else {
            state = "—";
        }
        lv_obj_t *row = table_row(results);
        snprintf(buf, sizeof buf, "%u/tcp", (unsigned)p->port);
        lv_obj_t *port = label(row, buf, 0xffffff, true);
        lv_obj_set_width(port, 152);
        lv_obj_t *service = label(row, netscan_port_service(p->port), 0xa8b4bf, true);
        lv_obj_set_width(service, 0);
        lv_obj_set_flex_grow(service, 1);
        lv_obj_set_height(service, lv_font_get_line_height(&aether_font_26));
        os_ui_label_scroll_circular(service);
        uint32_t color;
        if (p->state == NETSCAN_PORT_OPEN) {
            color = 0x3fb950;
        } else if (p->state == NETSCAN_PORT_TIMEOUT) {
            color = 0xf0b849;
        } else {
            color = 0xa8b4bf;
        }
        lv_obj_t *status = label(row, state, color, true);
        lv_obj_set_width(status, s_wide ? 200 : 150);
        lv_label_set_long_mode(status, LV_LABEL_LONG_MODE_WRAP);
    }
}

static void status_update(void)
{
    if (!s_status) {
        return;
    }
    char buf[128];
    if (s_snap.resolving) {
        snprintf(buf, sizeof buf, "%s", T(N_RESOLVING));
    } else if (s_snap.busy && s_snap.total) {
        snprintf(buf, sizeof buf, "%s  %u/%u", T(N_WORKING), s_snap.progress, s_snap.total);
    } else if (s_snap.busy) {
        snprintf(buf, sizeof buf, "%s", T(N_WORKING));
    } else if (s_snap.error) {
        int key;
        if (s_snap.error == NETSCAN_ERROR_ADDRESS) {
            key = N_ERR_ADDRESS;
        } else if (s_snap.error == NETSCAN_ERROR_MDNS) {
            key = N_ERR_MDNS;
        } else if (s_snap.error == NETSCAN_ERROR_ICMP) {
            key = N_ERR_ICMP;
        } else if (s_snap.error == NETSCAN_ERROR_INTERFACE) {
            key = N_ERR_INTERFACE;
        } else if (s_snap.error == NETSCAN_ERROR_RESOURCE) {
            key = N_ERR_RESOURCE;
        } else {
            key = N_ERR_RESOLVE;
        }
        snprintf(buf, sizeof buf, "%s", T(key));
    } else if (s_busy_mask & ~(1u << view_job(s_view))) {
        snprintf(buf, sizeof buf, "%s", T(N_BACKGROUND));
    } else {
        buf[0] = '\0';
    }
    lv_label_set_text(s_status, buf);
    lv_obj_set_hidden(s_status, !buf[0]);
}

/* Names and host metadata can arrive without advancing the scan counter. */
static uint32_t hosts_hash(void)
{
    const unsigned char *p = (const unsigned char *)s_snap.hosts;
    size_t size = s_snap.host_count * sizeof s_snap.hosts[0];
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < size; ++i) {
        hash = (hash ^ p[i]) * 16777619u;
    }
    p = (const unsigned char *)s_snap.services;
    size = s_snap.service_count * sizeof s_snap.services[0];
    for (size_t i = 0; i < size; ++i) {
        hash = (hash ^ p[i]) * 16777619u;
    }
    return (hash ^ (unsigned)s_snap.services_truncated) * 16777619u;
}

static void body_build(void)
{
    if (!s_body) {
        return;
    }
    if (lv_obj_get_child_count(s_body)) {
        if (s_host_list) {
            s_view_scroll[s_built_view] = lv_obj_get_scroll_y(s_host_list);
        } else if (s_results) {
            s_view_scroll[s_built_view] = lv_obj_get_scroll_y(s_results);
        } else {
            s_view_scroll[s_built_view] = lv_obj_get_scroll_y(s_body);
        }
    }
    int32_t scroll = s_view_scroll[s_view];
    int32_t list_scroll = s_view == V_LAN ? s_view_scroll[V_LAN] : 0;
    int32_t detail_scroll =
        s_detail_panel && strcmp(s_detail_ip, s_target) == 0 ? lv_obj_get_scroll_y(s_detail_panel) : 0;
    s_target_field = NULL;
    s_host_list = s_detail_panel = s_results = NULL;
    lv_obj_clean(s_body);
    lv_obj_set_scrollable(s_body, true);
    lv_obj_set_scroll_dir(s_body, LV_DIR_VER);
    for (int i = 0; i < V_COUNT; ++i) {
        lv_obj_set_style_bg_opa(s_tabs[i], i == s_view ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
    }
    switch (s_view) {
    case V_LAN:
        lan_view();
        break;
    case V_SERVICES:
        services_view();
        break;
    case V_PING:
        ping_view();
        break;
    case V_ROUTE:
        route_view();
        break;
    case V_PORTS:
        ports_view();
        break;
    default:
        break;
    }
    s_built_view = s_view;
    if (s_detail_panel) {
        snprintf(s_detail_ip, sizeof s_detail_ip, "%s", s_target);
    }
    status_update();
    if (scroll > 0 && lv_obj_is_scrollable(s_body)) {
        lv_obj_update_layout(s_body);
        lv_obj_scroll_to_y(s_body, scroll, LV_ANIM_OFF);
    }
    if (s_host_list && list_scroll > 0) {
        lv_obj_update_layout(s_host_list);
        lv_obj_scroll_to_y(s_host_list, list_scroll, LV_ANIM_OFF);
    }
    if (s_results && scroll > 0) {
        lv_obj_update_layout(s_results);
        lv_obj_scroll_to_y(s_results, scroll, LV_ANIM_OFF);
    }
    if (s_detail_panel && detail_scroll > 0) {
        lv_obj_update_layout(s_detail_panel);
        lv_obj_scroll_to_y(s_detail_panel, detail_scroll, LV_ANIM_OFF);
    }
    s_last_progress = s_snap.progress;
    s_last_hosts_hash = hosts_hash();
    s_last_items =
        s_snap.host_count + s_snap.service_count + s_snap.ping_count + s_snap.hop_count + s_snap.port_count;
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
    unsigned items =
        s_snap.host_count + s_snap.service_count + s_snap.ping_count + s_snap.hop_count + s_snap.port_count;
    if (s_detail_root && s_view == V_LAN) {
        lv_obj_t *content = lv_obj_get_child(s_detail_root, 0);
        if (content && !lv_obj_is_scrolling(content)) {
            for (unsigned i = 0; i < s_snap.host_count; ++i) {
                const netscan_host_t *h = &s_snap.hosts[i];
                /* s_detail_host is a whole-struct copy of a snapshot entry: a padding
                 * difference costs one redundant rebuild, never a missed one. */
                // NOLINTNEXTLINE(bugprone-suspicious-memory-comparison): a copy
                if (strcmp(h->ip, s_detail_host.ip) != 0 || memcmp(h, &s_detail_host, sizeof *h) == 0) {
                    continue;
                }
                int32_t scroll = lv_obj_get_scroll_y(content);
                s_detail_host = *h;
                lv_obj_clean(s_detail_root);
                detail_create(s_detail_root);
                content = lv_obj_get_child(s_detail_root, 0);
                lv_obj_update_layout(content);
                lv_obj_scroll_to_y(content, scroll, LV_ANIM_OFF);
                break;
            }
        }
    }
    if (os_view_depth() > 1) {
        return;
    }
    if (!s_body || lv_obj_is_scrolling(s_body) || (s_host_list && lv_obj_is_scrolling(s_host_list)) ||
        (s_results && lv_obj_is_scrolling(s_results)) ||
        (s_detail_panel && lv_obj_is_scrolling(s_detail_panel))) {
        return;
    }
    if (s_last_view == s_view && s_last_progress == s_snap.progress && s_last_hosts_hash == hosts_hash() &&
        s_last_items == items && s_last_busy == s_snap.busy && s_last_resolving == s_snap.resolving &&
        s_last_error == s_snap.error && s_last_busy_mask == s_busy_mask) {
        return;
    }
    if (s_editing) {
        status_update();
        return;
    }
    body_build();
}

static void build_face(void)
{
    lv_obj_set_flex_flow(s_root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(s_root, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_root, 0, LV_PART_MAIN);
    lv_obj_t *bar = plain(s_root);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, OS_TOUCH_FLOOR);
    lv_obj_set_style_pad_hor(bar, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_column(bar, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    static const int tab_names[] = {N_LAN, N_SERVICES, N_PING, N_ROUTE, N_PORTS};
    for (int i = 0; i < V_COUNT; ++i) {
        lv_obj_t *b = button(bar, T(tab_names[i]), tab_clicked, (void *)(intptr_t)i);
        lv_obj_set_width(b, 0);
        lv_obj_set_flex_grow(b, 1);
        lv_obj_t *face = lv_obj_get_child(b, 0);
        lv_obj_t *l = lv_obj_get_child(face, 0);
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_width(l, LV_PCT(100));
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_obj_center(l);
        s_tabs[i] = face;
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
    if (wide == s_wide || !s_root) {
        return;
    }
    if (s_host_list) {
        s_view_scroll[s_built_view] = lv_obj_get_scroll_y(s_host_list);
    } else if (s_results) {
        s_view_scroll[s_built_view] = lv_obj_get_scroll_y(s_results);
    } else {
        s_view_scroll[s_built_view] = lv_obj_get_scroll_y(s_body);
    }
    s_wide = wide;
    if (s_target_field) {
        snprintf(s_target, sizeof s_target, "%s", lv_textarea_get_text(s_target_field));
    }
    lv_obj_clean(s_root);
    s_body = s_status = s_target_field = s_host_list = s_detail_panel = s_results = NULL;
    build_face();
}

static void on_create(lv_obj_t *root)
{
    s_root = root;
    s_view = V_LAN;
    s_built_view = V_LAN;
    memset(s_view_scroll, 0, sizeof s_view_scroll);
    s_selected = -1;
    s_target[0] = '\0';
    s_detail_ip[0] = '\0';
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
    if (s_timer) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
    for (int job = NETSCAN_SCAN; job <= NETSCAN_PORTS; ++job) {
        svc_netscan_cancel((netscan_job_t)job);
    }
    wake_sync(0);
    s_detail_root = NULL;
    s_root = s_body = s_status = s_target_field = s_host_list = s_detail_panel = s_results = NULL;
}

static const os_app_t APP = {
    .id = "net",
    .name = app_name,
    .icon = AETHER_SYM_ETHERNET,
    .color = 0x4c8dff,
    .needs_internet = true,
    .on_create = on_create,
    .on_destroy = on_destroy,
};
void app_net_register(void)
{
    os_app_register(&APP);
}
