/*
 * Settings — the connections group: the radios, the networks around you, and
 * the unwanted-tracker watch.
 *
 * Split out of app_settings.c, which had reached 1 851 lines holding eighteen
 * screens and two string tables. Everything here answers one question — what is
 * this device talking to — and it is the part most likely to keep growing,
 * because joining a network is still ahead of us.
 *
 * The shell's layout vocabulary and its string table come through
 * settings_internal.h, so nothing here invents a card of its own shape.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "settings_internal.h"

#include "aether_font.h"
#include "aether_icons.h"
#include "os_core.h"
#include "codes.h"
#include "os_codeview.h"
#include "os_haptic.h"
#include "os_input.h"
#include "scan_table.h"
#include <time.h>

#include "net_creds.h"
#include "svc_net.h"
#include "svc_scan.h"
#include "board.h"
#include "mesh_config.h"
#include "esp_random.h"
#include "svc_mesh.h"
#include "esp_timer.h"
#include "mesh_position.h"
#include "mesh_url.h"
#include "mesh_presets.h"

/* --- background services (the control centre's other two toggles) --- */

/* One handler for the four radios. os_radio_set() owns the exclusion rule —
 * the C6 runs one mode — so the switch you did not touch moves on its own, and
 * the mirror timer is what makes it visible without rebuilding the screen. */
static void radio_cb(lv_event_t *e)
{
    os_radio_t r = (os_radio_t)(uintptr_t)lv_event_get_user_data(e);
    os_radio_set(r, lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
}
static void trackers_cb(lv_event_t *e)
{
    os_svc_set_enabled(OS_SVC_TRACKERS,
                       lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
}
void settings_airplane_cb(lv_event_t *e)
{
    os_airplane_set(lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
}

/* One screen per radio, the way a phone does it, instead of a single
 * "Background services" list. Each is now a place a radio's own settings can
 * grow into — Wi-Fi wants a network list and a password, Meshtastic wants a
 * region and a channel — which the one shared screen had nowhere to put. */

static void radio_switch(lv_obj_t *c, int label, os_radio_t r, int (*read)(void))
{
    lv_obj_t *row = settings_row(c, settings_d(label));
    lv_obj_t *sw = lv_switch_create(row);
    lv_obj_add_event_cb(sw, radio_cb, LV_EVENT_VALUE_CHANGED,
                        (void *)(uintptr_t)r);
    settings_mirror_add(sw, MIRROR_SWITCH, read);
}

static void radio_note(lv_obj_t *c, const char *text)
{
    lv_obj_t *n = lv_label_create(c);
    lv_label_set_text(n, text);
    lv_label_set_long_mode(n, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(n, LV_PCT(100));
    lv_obj_set_style_text_color(n, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_set_style_pad_ver(n, 10, LV_PART_MAIN);
}

/* Signal as bars, because dBm is a logarithmic scale most people cannot place.
 * The thresholds are the usual Wi-Fi ones: -55 is excellent, -67 is the floor
 * for video, -75 is workable, -85 is barely there. */
static const char *wifi_bars(float dbm)
{
    if (dbm >= -55.0f) return AETHER_SYM_WIFI_4;
    if (dbm >= -67.0f) return AETHER_SYM_WIFI_3;
    if (dbm >= -75.0f) return AETHER_SYM_WIFI_2;
    if (dbm >= -85.0f) return AETHER_SYM_WIFI_1;
    return AETHER_SYM_WIFI_0;
}

/* One network: name, signal, and whether it will ask for a password.
 *
 * The padlock shows only when there IS one — an open network gets no icon
 * rather than an open padlock, so the eye can find the exceptions. It comes
 * from scan_auth_is_open(), which deliberately keeps OWE out of "open": OWE
 * takes no password but is encrypted, and calling it open would be a lie about
 * the traffic. */

/* ------------------------------------------------- one network, in detail
 *
 * Everything here comes from having LISTENED. The fields that only exist once
 * you are on the network — address, gateway, DNS — are deliberately absent
 * rather than shown as dashes: a column of dashes does not inform, it just
 * looks broken. They arrive with the section that can fill them.
 *
 * There is no "Join" button either. Joining needs the co-processor, which is
 * not fitted, and this codebase's own rule is that a control which cannot work
 * is worse than no control (os_ctrl's screenshot tile follows it too).
 */
static uint8_t s_net_bssid[6];

/* The password field, alive only while the network screen is up. */
static lv_obj_t *s_pass;
static void share_net_cb(lv_event_t *e);

static const scan_net_t *net_selected(void)
{
    /* Looked up by BSSID every time rather than held as a pointer: the table
     * is re-sorted and aged under us, so a pointer taken at build time is a
     * different network a second later, or freed. */
    const scan_net_table_t *t = svc_scan_networks();
    for (size_t i = 0; i < t->n; i++)
        if (memcmp(t->e[i].bssid, s_net_bssid, 6) == 0) return &t->e[i];
    return NULL;
}

/* The last minute of signal, drawn rather than tabulated: the shape is the
 * point — whether it is steady, drifting or bouncing — and no three numbers
 * carry that. Scaled to its own min/max, so a flat weak trace still reads as
 * flat instead of as a line at the bottom. */
static void spark_draw(lv_event_t *ev)
{
    lv_obj_t *o = lv_event_get_target(ev);
    lv_layer_t *layer = lv_event_get_layer(ev);
    const scan_net_t *n = net_selected();
    if (!n) return;

    int8_t h[SCAN_HIST_LEN];
    size_t cnt = scan_net_history(n, h, SCAN_HIST_LEN);
    if (cnt < 2) return;

    lv_area_t a;
    lv_obj_get_coords(o, &a);
    int32_t w = lv_area_get_width(&a), ht = lv_area_get_height(&a);

    int lo = h[0], hi = h[0];
    for (size_t i = 1; i < cnt; i++) {
        if (h[i] < lo) lo = h[i];
        if (h[i] > hi) hi = h[i];
    }
    if (hi - lo < 6) { int mid = (hi + lo) / 2; lo = mid - 3; hi = mid + 3; }

    lv_draw_line_dsc_t l;
    lv_draw_line_dsc_init(&l);
    l.color = lv_color_hex(0x58a6ff);
    l.width = 2;
    l.opa = LV_OPA_COVER;
    l.round_start = l.round_end = 1;
    for (size_t i = 1; i < cnt; i++) {
        float x0 = (float)(i - 1) * (float)w / (float)(cnt - 1);
        float x1 = (float)i       * (float)w / (float)(cnt - 1);
        float y0 = (float)ht - (float)(h[i-1] - lo) * (float)ht / (float)(hi - lo);
        float y1 = (float)ht - (float)(h[i]   - lo) * (float)ht / (float)(hi - lo);
        l.p1.x = (float)a.x1 + x0; l.p1.y = (float)a.y1 + y0;
        l.p2.x = (float)a.x1 + x1; l.p2.y = (float)a.y1 + y1;
        lv_draw_line(layer, &l);
    }
}

/* A small heading above a card, so "what the signal is doing" and "what the
 * network is" read as two answers rather than one list of nine rows. */
void settings_group_head(lv_obj_t *root, const char *text)
{
    lv_obj_t *h = lv_label_create(root);
    lv_label_set_text(h, text);
    lv_obj_set_style_text_color(h, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_set_style_pad_left(h, 4, LV_PART_MAIN);
    lv_obj_set_style_pad_top(h, 6, LV_PART_MAIN);
}

/* Seconds while that reads naturally, minutes once it does not. A network heard
 * for 2 400 s is one heard for 40 minutes, and only one of those is a fact
 * anybody can hold. */
static void duration_str(char *out, size_t cap, uint32_t secs)
{
    if (secs < 120) snprintf(out, cap, "%lu s", (unsigned long)secs);
    else            snprintf(out, cap, "%lu min", (unsigned long)(secs / 60));
}

/* ==========================================================================
 * Joining a Wi-Fi network.
 *
 * Three screens and not one, in this order for a reason PHASE5-WIFI-JOIN §3.1
 * spells out: joining STOPS REMOTE ID, the person cannot deduce that, and
 * asking for the password first means warning them after they have already
 * spent the effort of thumbing in twenty characters.
 * ========================================================================== */

static lv_obj_t *s_wj_body;     /* swapped between form, progress and result */
static lv_obj_t *s_wj_pass;
static lv_timer_t *s_wj_tick;
static char       s_wj_ssid[NET_SSID_MAX];
/* What was typed, kept across the rebuild that a failure causes.
 *
 * §3.3: the field KEEPS what was typed on a rejected password. Clearing it
 * punishes a one-letter slip, and on a twenty-character WPA key thumbed into a
 * small screen a one-letter slip is the norm, not the exception. The rebuild
 * destroys the textarea, so the text has to live somewhere else. */
static char       s_wj_typed[NET_PASS_MAX];
static lv_obj_t  *s_wj_ident;
static lv_obj_t  *s_wj_user;
static scan_cred_t s_wj_cred;
static bool       s_wj_open;                     /* open, as opposed to OWE */
static char       s_wj_ident_txt[NET_IDENT_MAX];
static char       s_wj_user_txt[NET_IDENT_MAX];

static void wj_build(lv_obj_t *parent);

static void wj_rebuild(void)
{
    if (s_wj_body == NULL) return;
    if (s_wj_pass != NULL)
        snprintf(s_wj_typed, sizeof s_wj_typed, "%s", lv_textarea_get_text(s_wj_pass));
    if (s_wj_ident != NULL)
        snprintf(s_wj_ident_txt, sizeof s_wj_ident_txt, "%s", lv_textarea_get_text(s_wj_ident));
    if (s_wj_user != NULL)
        snprintf(s_wj_user_txt, sizeof s_wj_user_txt, "%s", lv_textarea_get_text(s_wj_user));
    lv_obj_clean(s_wj_body);
    s_wj_pass = s_wj_ident = s_wj_user = NULL;
    wj_build(s_wj_body);
}

static void wj_tick_cb(lv_timer_t *t)
{
    (void)t;
    svc_net_poll();
    static net_join_state_t last = NET_JOIN_IDLE;
    net_join_t j;
    svc_net_wifi_join_state(&j);
    /* Only when the phase actually moves. Rebuilding every tick would delete
     * the password field under the finger, which is the bug the BLE list
     * already learned the hard way. */
    if (j.state != last) { last = j.state; wj_rebuild(); }
}

static void wj_show_cb(lv_event_t *e)
{
    (void)e;
    if (s_wj_pass == NULL) return;
    const bool hidden = lv_textarea_get_password_mode(s_wj_pass);
    lv_textarea_set_password_mode(s_wj_pass, !hidden);
}

static void wj_join_cb(lv_event_t *e)
{
    (void)e;
    const char *pass  = s_wj_pass  ? lv_textarea_get_text(s_wj_pass)  : "";
    const char *ident = s_wj_ident ? lv_textarea_get_text(s_wj_ident) : "";
    const char *user  = s_wj_user  ? lv_textarea_get_text(s_wj_user)  : "";
    os_input_hide();

    /* Remembered on the ATTEMPT, not on success. A password that was right and
     * a network that was out of range look identical from here, and making
     * somebody retype a correct password because the join failed for an
     * unrelated reason is the annoyance the store exists to remove. A wrong one
     * is overwritten by the next attempt. */
    net_creds_put(s_wj_ssid, pass, ident, user, (uint32_t)time(NULL));
    net_creds_save();

    svc_net_wifi_join(s_wj_ssid, pass);
    wj_rebuild();
}

static void wj_forget_cb(lv_event_t *e)
{
    (void)e;
    if (net_creds_forget(s_wj_ssid)) net_creds_save();
    s_wj_typed[0] = s_wj_ident_txt[0] = s_wj_user_txt[0] = '\0';
    wj_rebuild();
}

static void wj_disconnect_cb(lv_event_t *e)
{
    (void)e;
    svc_net_wifi_disconnect();
    wj_rebuild();
}

static const char *wj_phase_text(net_join_state_t st)
{
    switch (st) {
    case NET_JOIN_SWITCHING:   return settings_d(D_WJ_SWITCHING);
    case NET_JOIN_ASSOCIATING: return settings_d(D_WJ_ASSOC);
    case NET_JOIN_GETTING_IP:  return settings_d(D_WJ_DHCP);
    default:                   return settings_d(D_WJ_DONE);
    }
}

static const char *wj_err_text(net_err_t e)
{
    switch (e) {
    case NET_ERR_BAD_PASSWORD: return settings_d(D_WJ_E_PASS);
    case NET_ERR_NOT_FOUND:    return settings_d(D_WJ_E_NOTFOUND);
    case NET_ERR_NO_ADDRESS:   return settings_d(D_WJ_E_NOADDR);
    case NET_ERR_CAPTIVE:      return settings_d(D_WJ_E_CAPTIVE);
    case NET_ERR_COPROC:       return settings_d(D_WJ_E_COPROC);
    default:                   return settings_d(D_WJ_E_OTHER);
    }
}

static void wj_build(lv_obj_t *parent)
{
    net_join_t j;
    svc_net_wifi_join_state(&j);

    if (j.state == NET_JOIN_SWITCHING || j.state == NET_JOIN_ASSOCIATING ||
        j.state == NET_JOIN_GETTING_IP) {
        /* The phase, not a spinner alone. §3.2: three of the failures are only
         * tellable apart by how far it got, so how far it got is on screen.
         *
         * Both centred. The parent is a flex column whose default cross-axis
         * alignment is START, so the spinner sat against the left edge with the
         * text under it — which reads as a layout accident rather than a
         * deliberate waiting screen. */
        /* In its own full-width box. A flex column IGNORES an alignment style
         * on the child — it places children by its own cross-axis rule — so
         * LV_ALIGN_CENTER on the spinner did nothing and it sat against the
         * left edge. Setting the alignment on the parent instead would leak
         * into the form state, which shares this container. */
        lv_obj_t *box = lv_obj_create(parent);
        lv_obj_set_width(box, LV_PCT(100));
        lv_obj_set_height(box, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(box, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(box, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(box, 0, LV_PART_MAIN);
        lv_obj_set_style_margin_top(box, 24, LV_PART_MAIN);
        lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_flex_flow(box, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);

        lv_obj_t *sp = lv_spinner_create(box);
        lv_obj_set_size(sp, 40, 40);

        lv_obj_t *l = lv_label_create(parent);
        lv_label_set_text(l, wj_phase_text(j.state));
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(l, LV_PCT(100));
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_obj_set_style_margin_top(l, 16, LV_PART_MAIN);
        return;
    }

    if (j.state == NET_JOIN_DONE) {
        /* The Wi-Fi backend's own address, not svc_net_get()'s merged answer.
         * Ethernet wins that merge — correctly — so on a device with a cable in
         * it this screen would otherwise report the wired address as the result
         * of the join that just happened. */
        net_status_t st;
        if (!svc_net_wifi_status(&st)) svc_net_get(&st);
        lv_obj_t *c = settings_card(parent);
        settings_info_row(c, settings_d(D_WJ_DONE), st.ip[0] ? st.ip : "—");
        lv_obj_t *b = lv_button_create(parent);
        lv_obj_set_width(b, LV_PCT(100));
        lv_obj_set_style_bg_color(b, lv_color_hex(0x2b1416), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(b, wj_disconnect_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *bl = lv_label_create(b);
        lv_label_set_text(bl, settings_d(D_WJ_DISCONNECT));
        lv_obj_set_style_text_color(bl, lv_color_hex(0xff9d9d), LV_PART_MAIN);
        lv_obj_center(bl);
        return;
    }

    if (j.state == NET_JOIN_FAILED) {
        radio_note(parent, wj_err_text(j.err));
        /* Which failures get the form back is the whole of §3.3. Out of range,
         * WPA3 and a dead co-processor are not password problems, and offering
         * the field again would tell somebody to retype something that was
         * never wrong. */
        const bool retype = (j.err == NET_ERR_BAD_PASSWORD || j.err == NET_ERR_OTHER);
        if (!retype) return;
    }

    /* The form, in whichever of its three shapes this network needs.
     *
     * WPA3 is NOT one of the shapes, and that is the point: both chips do
     * WPA3-Personal with SAE on by default and pick it automatically on a
     * transition-mode network, so a WPA3 network is a WPA2 network with a
     * better handshake and exactly the same single field. */
    if (s_wj_cred == SCAN_CRED_NONE) {
        /* Nothing to type — but the two reasons for that are opposite, and a
         * screen that treats them the same is giving bad advice about the
         * traffic. */
        radio_note(parent, settings_d(s_wj_open ? D_WJ_OPENNET : D_WJ_OWE));
        lv_obj_t *ob = lv_button_create(parent);
        lv_obj_set_width(ob, LV_PCT(100));
        lv_obj_set_style_bg_color(ob, lv_color_hex(0x238636), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(ob, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(ob, wj_join_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *obl = lv_label_create(ob);
        lv_label_set_text(obl, settings_d(D_WJ_JOIN));
        lv_obj_center(obl);
        return;
    }

    lv_obj_t *c = settings_card(parent);

    if (s_wj_cred == SCAN_CRED_ENTERPRISE) {
        lv_obj_t *ir = settings_row(c, settings_d(D_WJ_IDENT));
        s_wj_ident = lv_textarea_create(ir);
        lv_obj_set_width(s_wj_ident, 200);
        lv_textarea_set_one_line(s_wj_ident, true);
        lv_textarea_set_max_length(s_wj_ident, NET_IDENT_MAX - 1);
        if (s_wj_ident_txt[0]) lv_textarea_set_text(s_wj_ident, s_wj_ident_txt);
        os_input_bind(s_wj_ident);

        lv_obj_t *ur = settings_row(c, settings_d(D_WJ_USER));
        s_wj_user = lv_textarea_create(ur);
        lv_obj_set_width(s_wj_user, 200);
        lv_textarea_set_one_line(s_wj_user, true);
        lv_textarea_set_max_length(s_wj_user, NET_IDENT_MAX - 1);
        if (s_wj_user_txt[0]) lv_textarea_set_text(s_wj_user, s_wj_user_txt);
        os_input_bind(s_wj_user);
    }

    lv_obj_t *r = settings_row(c, settings_d(D_WJ_PASS));
    s_wj_pass = lv_textarea_create(r);
    lv_obj_set_width(s_wj_pass, 170);
    lv_textarea_set_one_line(s_wj_pass, true);
    lv_textarea_set_password_mode(s_wj_pass, true);
    lv_textarea_set_max_length(s_wj_pass, NET_PASS_MAX - 1);
    if (s_wj_typed[0]) lv_textarea_set_text(s_wj_pass, s_wj_typed);
    os_input_bind(s_wj_pass);

    lv_obj_t *sh = lv_button_create(r);
    lv_obj_set_style_bg_opa(sh, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(sh, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(sh, wj_show_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *shl = lv_label_create(sh);
    lv_label_set_text(shl, settings_d(D_WJ_SHOW));
    lv_obj_set_style_text_color(shl, lv_color_hex(0x4c8dff), LV_PART_MAIN);
    lv_obj_center(shl);

    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_width(b, LV_PCT(100));
    lv_obj_set_style_bg_color(b, lv_color_hex(0x238636), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, wj_join_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bl = lv_label_create(b);
    lv_label_set_text(bl, settings_d(D_WJ_JOIN));
    lv_obj_center(bl);

    /* Said where the password is typed, not in a manual. */
    if (s_wj_cred == SCAN_CRED_ENTERPRISE) radio_note(parent, settings_d(D_WJ_ENT_NOTE));
    radio_note(parent, settings_d(D_WJ_NOSAVE));

    if (net_creds_find(s_wj_ssid) != NULL) {
        lv_obj_t *fb = lv_button_create(parent);
        lv_obj_set_width(fb, LV_PCT(100));
        lv_obj_set_style_bg_opa(fb, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(fb, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(fb, wj_forget_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *fl = lv_label_create(fb);
        lv_label_set_text(fl, settings_d(D_WJ_FORGET));
        lv_obj_set_style_text_color(fl, lv_color_hex(0xff9d9d), LV_PART_MAIN);
        lv_obj_center(fl);
    }
}

static void wj_create(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root);
    s_wj_body = c;
    wj_build(c);
    if (s_wj_tick) lv_timer_delete(s_wj_tick);
    s_wj_tick = lv_timer_create(wj_tick_cb, 250, NULL);
}

static void wj_destroy(void)
{
    if (s_wj_tick) { lv_timer_delete(s_wj_tick); s_wj_tick = NULL; }
    s_wj_body = NULL;
    s_wj_pass = NULL;
    /* Wiped on the way out. It is only here to survive a retype, and a password
     * sitting in RAM after the screen is gone is the same mistake as storing
     * one in plain flash, just smaller. */
    memset(s_wj_typed, 0, sizeof s_wj_typed);
    memset(s_wj_ident_txt, 0, sizeof s_wj_ident_txt);
    memset(s_wj_user_txt, 0, sizeof s_wj_user_txt);
}

static void wj_open(lv_event_t *e)
{
    (void)e;
    const os_view_t v = {.title = settings_d(D_WJ_TITLE),
                         .on_create = wj_create, .on_destroy = wj_destroy};
    os_view_push(&v);
}

/* The screen a phone does not need. */
static void wifi_warn_create(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root);
    radio_note(c, settings_d(D_WJ_COST));
    radio_note(c, settings_d(D_WJ_BACK));
    radio_note(c, settings_d(D_WJ_ETH_FREE));

    lv_obj_t *b = lv_button_create(c);
    lv_obj_set_width(b, LV_PCT(100));
    lv_obj_set_style_bg_color(b, lv_color_hex(0x1f6feb), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, wj_open, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bl = lv_label_create(b);
    lv_label_set_text(bl, settings_d(D_WJ_CONTINUE));
    lv_obj_center(bl);
}

static void wifi_warn_open(lv_event_t *e)
{
    (void)e;
    const scan_net_t *n = net_selected();
    if (n == NULL) return;
    snprintf(s_wj_ssid, sizeof s_wj_ssid, "%s", n->ssid);
    s_wj_cred = scan_auth_credentials((scan_auth_t)n->auth);
    s_wj_open = scan_auth_is_open((scan_auth_t)n->auth);

    /* A network joined before comes back with its password already in the
     * field. Remembering the password and remembering to CONNECT are different
     * promises — §1.2 forbids the second, because rejoining unasked would switch
     * the aircraft receiver off by itself. */
    net_creds_load();
    const net_cred_t *saved = net_creds_find(s_wj_ssid);
    if (saved != NULL) {
        snprintf(s_wj_typed, sizeof s_wj_typed, "%s", saved->password);
        snprintf(s_wj_ident_txt, sizeof s_wj_ident_txt, "%s", saved->identity);
        snprintf(s_wj_user_txt, sizeof s_wj_user_txt, "%s", saved->username);
    } else {
        s_wj_typed[0] = s_wj_ident_txt[0] = s_wj_user_txt[0] = '\0';
    }
    const os_view_t v = {.title = settings_d(D_WJ_TITLE), .on_create = wifi_warn_create};
    os_view_push(&v);
}

static void net_info_create(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root);
    const scan_net_t *n = net_selected();
    if (!n) { settings_info_row(c, settings_d(D_SIGNAL), "—"); return; }

    /* settings_detail_root() hands back a card already made, so the first heading has to
     * be moved above it rather than added before it. */
    settings_group_head(root, settings_d(D_SIGNAL));
    lv_obj_move_to_index(lv_obj_get_child(root, lv_obj_get_child_count(root) - 1), 0);

    char buf[64];

    /* --- signal --- */
    lv_obj_t *r = settings_row(c, settings_d(D_NOW));
    snprintf(buf, sizeof buf, "%d dBm", (int)lroundf(n->rssi.value));
    lv_obj_t *v = lv_label_create(r);
    lv_label_set_text(v, buf);
    lv_obj_set_style_text_color(v, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_t *bars = lv_label_create(r);
    lv_label_set_text(bars, wifi_bars(n->rssi.value));
    lv_obj_set_style_text_font(bars, &aether_icons_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(bars, lv_color_hex(0xe6edf3), LV_PART_MAIN);

    lv_obj_t *sr = settings_row(c, settings_d(D_LAST60));
    lv_obj_t *sp = lv_obj_create(sr);
    lv_obj_set_size(sp, 170, 34);
    lv_obj_set_style_bg_opa(sp, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(sp, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(sp, 0, LV_PART_MAIN);
    lv_obj_remove_flag(sp, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(sp, spark_draw, LV_EVENT_DRAW_MAIN, NULL);

    /* --- the network --- */
    settings_group_head(root, settings_d(D_NET));
    c = settings_card(root);
    settings_info_row(c, settings_d(D_SECURITY), scan_auth_is_open((scan_auth_t)n->auth)
                               ? settings_d(D_OPEN_NET) : scan_auth_name((scan_auth_t)n->auth));
    snprintf(buf, sizeof buf, "%u", n->channel);
    settings_info_row(c, settings_d(D_CHANNEL), buf);
    settings_info_row(c, settings_d(D_BAND), "2,4 GHz");
    scan_phy_str(buf, sizeof buf, n->phy, n->sec);
    settings_info_row(c, settings_d(D_PHY), buf[0] ? buf : "—");
    snprintf(buf, sizeof buf, "%02X:%02X:%02X:%02X:%02X:%02X",
             n->bssid[0], n->bssid[1], n->bssid[2],
             n->bssid[3], n->bssid[4], n->bssid[5]);
    settings_info_row(c, settings_d(D_BSSID), buf);
    duration_str(buf, sizeof buf, (lv_tick_get() - n->first_seen_ms) / 1000);
    settings_info_row(c, settings_d(D_SEEN_SINCE), buf);
    snprintf(buf, sizeof buf, "%lu", (unsigned long)n->sightings);
    settings_info_row(c, settings_d(D_BEACONS), buf);

    /* --- hand it to a phone ---
     *
     * The device cannot join this network, but it can show a code that lets a
     * phone join it -- which needs nothing from the co-processor and works
     * today. The password has to be typed because nothing here knows it: we
     * heard the beacon, not the credentials. */
    settings_group_head(root, settings_d(D_SHARE_NET));
    lv_obj_t *sc = settings_card(root);

    s_pass = lv_textarea_create(sc);
    lv_obj_set_width(s_pass, LV_PCT(100));
    lv_textarea_set_one_line(s_pass, true);
    lv_textarea_set_password_mode(s_pass, true);
    lv_textarea_set_placeholder_text(s_pass, settings_d(D_PASS_HINT));
    lv_obj_set_style_bg_color(s_pass, lv_color_hex(0x0d1117), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_pass, 0, LV_PART_MAIN);
    os_input_bind(s_pass);
    /* Open networks take no password, so do not ask for one. */
    if (scan_auth_is_open((scan_auth_t)n->auth)) lv_obj_add_flag(s_pass, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *sb = lv_button_create(sc);
    lv_obj_set_width(sb, LV_PCT(100));
    lv_obj_set_style_bg_color(sb, lv_color_hex(0x1f6feb), LV_PART_MAIN);
    lv_obj_set_style_radius(sb, 10, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(sb, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(sb, share_net_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *sbl = lv_label_create(sb);
    lv_label_set_text(sbl, settings_d(D_SHARE_QR));
    lv_obj_center(sbl);

    /* Joining. Behind a warning screen, never straight to a password field —
     * see wifi_warn_create(). */
    lv_obj_t *jb = lv_button_create(sc);
    lv_obj_set_width(jb, LV_PCT(100));
    lv_obj_set_style_bg_color(jb, lv_color_hex(0x238636), LV_PART_MAIN);
    lv_obj_set_style_radius(jb, 10, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(jb, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(jb, wifi_warn_open, LV_EVENT_CLICKED, NULL);
    lv_obj_t *jbl = lv_label_create(jb);
    lv_label_set_text(jbl, settings_d(D_WJ_TITLE));
    lv_obj_center(jbl);

    /* No radio yet: say that instead of offering a button that does nothing. */
    if (!svc_net_wifi_available()) {
        lv_obj_add_state(jb, LV_STATE_DISABLED);
        radio_note(root, settings_d(D_WJ_NOBACKEND));
    }
}

static void share_net_cb(lv_event_t *e)
{
    (void)e;
    const scan_net_t *n = net_selected();
    if (!n) return;

    bool open = scan_auth_is_open((scan_auth_t)n->auth);
    const char *pass = (!open && s_pass) ? lv_textarea_get_text(s_pass) : "";
    /* WPA covers WPA2 and WPA3 as far as every phone's parser is concerned;
     * WEP is the only other thing worth naming, and OWE takes no password but
     * is not "nopass" either -- it is encrypted, and saying otherwise would be
     * a lie about the traffic. */
    const char *sec = open ? "nopass" : "WPA";

    char payload[256];
    codes_payload_wifi(payload, sizeof payload,
                       n->ssid[0] ? n->ssid : "", pass, sec, n->ssid[0] == 0);
    os_input_hide();
    os_codeview_show(payload, settings_d(D_SHARE_NET),
                     n->ssid[0] ? n->ssid : settings_d(D_HIDDEN));
}

static void net_clicked(lv_event_t *e)
{
    const scan_net_t *n = lv_event_get_user_data(e);
    memcpy(s_net_bssid, n->bssid, 6);
    os_haptic_tick();
    /* The title is the SSID, so it has to be copied: os_view_push copies the
     * string, but the row it came from may be gone by the time we look again. */
    static char title[SCAN_SSID_MAX];
    snprintf(title, sizeof title, "%s", n->ssid[0] ? n->ssid : settings_d(D_HIDDEN));
    os_view_t vw = { .title = title, .on_create = net_info_create };
    os_view_push(&vw);
}

static void net_row(lv_obj_t *card, const scan_net_t *n)
{
    lv_obj_t *r = settings_row(card, n->ssid[0] ? n->ssid : settings_d(D_HIDDEN));
    lv_obj_add_event_cb(r, net_clicked, LV_EVENT_CLICKED, (void *)n);

    /* The name takes the slack; everything after it sits in fixed columns.
     * settings_row spaces its children apart, which is right for a label and one
     * control and wrong for a table — the readings came out ragged, each row's
     * dBm at its own x depending on how long the name was. */
    lv_obj_t *name = lv_obj_get_child(r, 0);
    lv_obj_set_flex_grow(name, 1);
    lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);

    /* The padlock's column exists whether or not there is a padlock in it, so
     * an open network does not pull the whole row left. Open gets no icon
     * rather than an open padlock, so the eye can find the exceptions.
     * scan_auth_is_open() keeps OWE out of "open" on purpose: it takes no
     * password but is encrypted, and calling it open would be a lie about the
     * traffic. */
    lv_obj_t *lk = lv_label_create(r);
    lv_obj_set_width(lk, 22);
    lv_label_set_text(lk, scan_auth_is_open((scan_auth_t)n->auth)
                          ? "" : AETHER_SYM_LOCK);
    lv_obj_set_style_text_font(lk, &aether_icons_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(lk, lv_color_hex(0x8b949e), LV_PART_MAIN);

    char sig[16];
    snprintf(sig, sizeof sig, "%d dBm", (int)lroundf(n->rssi.value));
    lv_obj_t *db = lv_label_create(r);
    lv_obj_set_width(db, 76);
    lv_obj_set_style_text_align(db, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_label_set_text(db, sig);
    lv_obj_set_style_text_font(db, &aether_font_16, LV_PART_MAIN);
    lv_obj_set_style_text_color(db, lv_color_hex(0x8b949e), LV_PART_MAIN);

    lv_obj_t *bars = lv_label_create(r);
    lv_obj_set_width(bars, 26);
    lv_obj_set_style_text_align(bars, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_label_set_text(bars, wifi_bars(n->rssi.value));
    lv_obj_set_style_text_font(bars, &aether_icons_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(bars, lv_color_hex(0xe6edf3), LV_PART_MAIN);
}

void settings_wifi_detail(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root);
    radio_switch(c, D_WIFI, OS_RADIO_WIFI, settings_rd_wifi);

    /* The networks around you, which the scanner already has whichever mode
     * the co-processor is in. Joining one needs credentials and the hosted
     * stack, neither of which exists yet — so this lists what is really there
     * and does not offer a button that would do nothing. */
    const scan_net_table_t *t = svc_scan_networks();
    for (size_t i = 0; i < t->n && i < 16; i++) net_row(c, &t->e[i]);
    radio_note(c, settings_d(D_WIFI_NOTE));
    settings_mirror_start(c);
}

void settings_bt_detail(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root);
    radio_switch(c, D_BT, OS_RADIO_BT, settings_rd_bt);
    radio_note(c, settings_d(D_BT_NOTE));

    /* The tracker watch lives here rather than in its own section: it is a
     * watch over the Bluetooth scan, and it is where somebody looking for
     * "why did my device warn me about a tag" would go. */
    lv_obj_t *c2 = settings_card(root);
    lv_obj_t *row = settings_row(c2, settings_d(D_TRACKERS));
    lv_obj_t *sw = lv_switch_create(row);
    lv_obj_add_event_cb(sw, trackers_cb, LV_EVENT_VALUE_CHANGED, NULL);
    settings_mirror_add(sw, MIRROR_SWITCH, settings_rd_trk);
    radio_note(root, settings_d(D_TRACKERS_NOTE));

    settings_mirror_start(c);
}

void settings_rid_detail(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root);
    radio_switch(c, D_RID_BG, OS_RADIO_RID, settings_rd_rid);
    radio_note(c, settings_d(D_RID_NOTE));
    settings_mirror_start(c);
}

/* --- Meshtastic: the radio's own settings ---
 *
 * The screen the file header above anticipated ("Meshtastic wants a region and
 * a channel"). It edits mesh_config_t and writes it straight through: there is
 * no apply button because there is nothing to apply it to yet, and a settings
 * screen that remembered changes in RAM until some future Save would lose them
 * on the first back-swipe.
 *
 * Every parameter shown under the preset is DERIVED, never typed. The bandwidth,
 * spreading factor, coding rate and frequency all come from mesh_presets[] and
 * the firmware's own slot arithmetic, so the line cannot drift from what the
 * radio would actually be configured with.
 */
static mesh_config_t s_mesh_cfg;
static lv_obj_t     *s_mesh_params;
static lv_obj_t     *s_mesh_prec;
static lv_obj_t     *s_mesh_long;
static lv_obj_t     *s_mesh_short;
static lv_obj_t     *s_mesh_name_note;

/* Both names travel over the air, so what is stored has to be what other nodes
 * will see. The short one has a MINIMUM as well as a maximum — the real client
 * says "2 to 4 characters" — and one character is not an abbreviation of
 * anything, so a too-short entry is refused and said rather than padded. */
static void mesh_name_cb(lv_event_t *e)
{
    (void)e;
    if (s_mesh_long == NULL || s_mesh_short == NULL) return;

    const char *ln = lv_textarea_get_text(s_mesh_long);
    const char *sn = lv_textarea_get_text(s_mesh_short);

    snprintf(s_mesh_cfg.long_name, sizeof s_mesh_cfg.long_name, "%s", ln ? ln : "");

    const size_t n = sn ? strlen(sn) : 0;
    if (n >= 2) {
        snprintf(s_mesh_cfg.short_name, sizeof s_mesh_cfg.short_name, "%s", sn);
        lv_label_set_text(s_mesh_name_note, settings_d(D_MESH_NAME_NOTE));
        lv_obj_set_style_text_color(s_mesh_name_note, lv_color_hex(0x7d8590),
                                    LV_PART_MAIN);
    } else if (n > 0) {
        /* Left as it was, and said. Silently keeping the old value while the
         * box shows something else is how somebody ends up on the mesh under a
         * name they thought they had changed. */
        lv_label_set_text(s_mesh_name_note, settings_d(D_MESH_SHORT_BAD));
        lv_obj_set_style_text_color(s_mesh_name_note, lv_color_hex(0xe5484d),
                                    LV_PART_MAIN);
        lv_textarea_set_text(s_mesh_short, s_mesh_cfg.short_name);
    }
    mesh_config_save(&s_mesh_cfg);
}
static lv_obj_t     *s_mesh_every;
static lv_obj_t     *s_mesh_smart;
static lv_obj_t     *s_mesh_dist;

/* The intervals worth offering, in seconds, and the distances in metres. The
 * device's own defaults (7200 s, 100 m) are in both lists so a stock config
 * lands on a real entry rather than being rounded to the nearest offer. */
static const uint16_t POS_EVERY_S[] = {900, 1800, 3600, 7200, 14400};
static const uint16_t POS_DIST_M[]  = {50, 100, 250, 500, 1000};
#define POS_EVERY_COUNT ((int)(sizeof POS_EVERY_S / sizeof *POS_EVERY_S))
#define POS_DIST_COUNT  ((int)(sizeof POS_DIST_M / sizeof *POS_DIST_M))

static uint32_t every_index(uint16_t s)
{
    for (int i = 0; i < POS_EVERY_COUNT; i++) if (POS_EVERY_S[i] == s) return (uint32_t)i;
    return 3;   /* 2 h, the device's own */
}
static uint32_t dist_index(uint16_t m)
{
    for (int i = 0; i < POS_DIST_COUNT; i++) if (POS_DIST_M[i] == m) return (uint32_t)i;
    return 1;   /* 100 m */
}

static void mesh_every_cb(lv_event_t *e)
{
    const uint32_t i = lv_dropdown_get_selected(lv_event_get_target(e));
    if (i >= (uint32_t)POS_EVERY_COUNT) return;
    s_mesh_cfg.position_interval_s = POS_EVERY_S[i];
    mesh_config_save(&s_mesh_cfg);
}
static void mesh_dist_cb(lv_event_t *e)
{
    const uint32_t i = lv_dropdown_get_selected(lv_event_get_target(e));
    if (i >= (uint32_t)POS_DIST_COUNT) return;
    s_mesh_cfg.position_min_distance_m = POS_DIST_M[i];
    mesh_config_save(&s_mesh_cfg);
}
static void mesh_smart_cb(lv_event_t *e);

/* The precisions worth offering. Not every value 1..32: most are squares nobody
 * would choose, and a list of thirty-two entries is not a choice, it is a
 * puzzle. These span "a city" to "a street" plus exact, and the labels are
 * computed from the truncation rule rather than written down beside it. */
static const uint8_t MESH_PREC_BITS[] = {11, 12, 13, 14, 16, 19, 32};
#define MESH_PREC_COUNT ((int)(sizeof MESH_PREC_BITS / sizeof *MESH_PREC_BITS))

static void prec_label(char *out, size_t cap, uint8_t bits)
{
    if (bits >= 32) { snprintf(out, cap, "%s", settings_d(D_MESH_POS_EXACT)); return; }
    const uint64_t cm = mesh_position_bucket_cm(bits);
    const uint32_t m = (uint32_t)(cm / 100u);
    if (m >= 1000) snprintf(out, cap, "~%u km", (unsigned)((m + 500) / 1000));
    else           snprintf(out, cap, "~%u m", (unsigned)m);
}

static uint32_t prec_index(uint8_t bits)
{
    for (int i = 0; i < MESH_PREC_COUNT; i++) {
        if (MESH_PREC_BITS[i] == bits) return (uint32_t)i;
    }
    return 0;   /* the coarsest — the safe end to land on */
}

/* Greyed out when broadcasting is off, because a precision that is not being
 * used is not a setting, it is a decoy. */
/* Every pointer below belongs to the detail screen, and os_view_pop() frees
 * that screen without telling anyone. Read one afterwards and it is a
 * use-after-free -- which is exactly what happened: the smoke sweep opened this
 * screen twice, and the second build called mesh_pos_sync() while s_mesh_every
 * still pointed at the first screen's dropdown. AddressSanitizer named it.
 *
 * So they are dropped both when the screen dies and before it is rebuilt. The
 * NULL guards in mesh_pos_sync() are only real once somebody does this. */
static void mesh_detail_forget(void)
{
    s_mesh_params = s_mesh_prec = s_mesh_long = s_mesh_short = NULL;
    s_mesh_name_note = s_mesh_every = s_mesh_smart = s_mesh_dist = NULL;
}

static void mesh_detail_gone(lv_event_t *e)
{
    (void)e;
    mesh_detail_forget();
}

static void mesh_pos_sync(void)
{
    /* Everything below the switch is greyed out when broadcasting is off, and
     * the movement distance is greyed out when movement is off: a control that
     * cannot affect anything is a decoy, not a setting. */
    const bool on = s_mesh_cfg.position_enabled;
    lv_obj_t *const gated[] = {s_mesh_prec, s_mesh_every, s_mesh_smart};
    for (size_t i = 0; i < sizeof gated / sizeof *gated; i++) {
        if (gated[i] == NULL) continue;
        if (on) lv_obj_remove_state(gated[i], LV_STATE_DISABLED);
        else    lv_obj_add_state(gated[i], LV_STATE_DISABLED);
    }
    if (s_mesh_dist != NULL) {
        if (on && s_mesh_cfg.position_smart) lv_obj_remove_state(s_mesh_dist, LV_STATE_DISABLED);
        else                                 lv_obj_add_state(s_mesh_dist, LV_STATE_DISABLED);
    }
}

static void mesh_smart_cb(lv_event_t *e)
{
    s_mesh_cfg.position_smart = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    mesh_config_save(&s_mesh_cfg);
    mesh_pos_sync();
}

static void mesh_share_cb(lv_event_t *e)
{
    const bool add_only = (uintptr_t)lv_event_get_user_data(e) != 0;
    char url[MESH_URL_MAX];
    if (mesh_url_encode(&s_mesh_cfg, add_only, url, sizeof url) == 0) return;
    os_codeview_show(url, settings_d(D_MESH_SHARE),
                     mesh_channel_effective_name(&s_mesh_cfg.channels[0]));
}

static void mesh_prec_cb(lv_event_t *e)
{
    const uint32_t i = lv_dropdown_get_selected(lv_event_get_target(e));
    if (i >= (uint32_t)MESH_PREC_COUNT) return;
    s_mesh_cfg.position_precision = MESH_PREC_BITS[i];
    mesh_config_save(&s_mesh_cfg);
}

static void mesh_pos_cb(lv_event_t *e)
{
    const bool on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    s_mesh_cfg.position_enabled = on;
    /* Turning it on must not silently mean "exact": land on the coarsest of the
     * offered options unless a precision was already chosen. */
    if (on && s_mesh_cfg.position_precision == MESH_POS_PRECISION_OFF) {
        s_mesh_cfg.position_precision = MESH_PREC_BITS[0];
        if (s_mesh_prec) lv_dropdown_set_selected(s_mesh_prec, 0);
    }
    mesh_config_save(&s_mesh_cfg);
    mesh_pos_sync();
}

/* "62.5 kHz · SF7 · CR 4/5 · 869.618 MHz · slot 4" — what the chosen preset
 * resolves to. Written out because a preset name means nothing to somebody
 * comparing against another node's screen. */
static void mesh_params_text(char *out, size_t cap, const mesh_preset_t *p)
{
    if (p == NULL) { snprintf(out, cap, "-"); return; }

    const uint8_t slot = mesh_preset_slot(p);
    const uint32_t hz = mesh_preset_freq_hz(p->bandwidth_hz, slot);

    char bw[16];
    if (p->bandwidth_hz % 1000 == 0) {
        snprintf(bw, sizeof bw, "%u kHz", (unsigned)(p->bandwidth_hz / 1000));
    } else {
        /* 62 500 Hz is 62.5 kHz, and rounding it to 62 or 63 would print a
         * bandwidth that does not exist. */
        snprintf(bw, sizeof bw, "%u.%u kHz", (unsigned)(p->bandwidth_hz / 1000),
                 (unsigned)((p->bandwidth_hz % 1000) / 100));
    }

    snprintf(out, cap, "%s " LV_SYMBOL_BULLET " SF%u " LV_SYMBOL_BULLET
                       " CR 4/%u " LV_SYMBOL_BULLET " %u.%03u MHz",
             bw, p->spread_factor, p->coding_rate,
             (unsigned)(hz / 1000000u), (unsigned)((hz / 1000u) % 1000u));
}

static void mesh_params_refresh(void)
{
    if (s_mesh_params == NULL) return;
    char line[96];
    mesh_params_text(line, sizeof line, mesh_preset_by_name(s_mesh_cfg.preset));
    lv_label_set_text(s_mesh_params, line);
}

static void mesh_preset_cb(lv_event_t *e)
{
    const uint32_t i = lv_dropdown_get_selected(lv_event_get_target(e));
    if (i >= mesh_preset_count) return;

    snprintf(s_mesh_cfg.preset, sizeof s_mesh_cfg.preset, "%s",
             mesh_presets[i].name);
    s_mesh_cfg.slot = mesh_presets[i].slot;
    /* Not housekeeping: a channel with an empty name hashes the PRESET's name,
     * so changing the preset moves the default channel's hash. Leaving the old
     * one behind would match nothing and look like a dead radio. */
    mesh_config_reprepare(&s_mesh_cfg);
    mesh_config_save(&s_mesh_cfg);
    mesh_params_refresh();
}

static void mesh_role_cb(lv_event_t *e)
{
    s_mesh_cfg.role = lv_dropdown_get_selected(lv_event_get_target(e)) == 1
                          ? MESH_ROLE_CLIENT_MUTE : MESH_ROLE_CLIENT;
    mesh_config_save(&s_mesh_cfg);
}

static void mesh_hops_cb(lv_event_t *e)
{
    s_mesh_cfg.hop_limit = (uint8_t)lv_dropdown_get_selected(lv_event_get_target(e));
    mesh_config_save(&s_mesh_cfg);
}

static void mesh_tx_cb(lv_event_t *e)
{
    s_mesh_cfg.tx_power_dbm = (int8_t)lv_slider_get_value(lv_event_get_target(e));
    mesh_config_save(&s_mesh_cfg);
    lv_obj_t *lbl = (lv_obj_t *)lv_event_get_user_data(e);
    if (lbl) {
        char v[16];
        snprintf(v, sizeof v, "%d dBm", s_mesh_cfg.tx_power_dbm);
        lv_label_set_text(lbl, v);
    }
}

/* ==========================================================================
 * The channel browser.
 *
 * It only lists what joining and sharing already manage — no editor, because a
 * channel is joined from a QR or a URL and hand-typing a base64 key on a phone
 * keyboard is how people end up on a mesh they cannot reach.
 *
 * WHAT IT IS FOR is the key. Meshtastic's stored PSK is not a key: a single
 * byte 0x01 — the ubiquitous "AQ==" — means "the published default key,
 * unchanged", and a channel using it is readable by anyone with the app. That
 * is not a fault, it is what the public channel IS, but a browser that lists
 * eight channels and says nothing about which of them are private is a browser
 * that lets somebody believe the wrong thing about where they are typing.
 * ========================================================================== */

typedef enum { CHAN_EMPTY, CHAN_CLEAR, CHAN_PUBLIC, CHAN_PRIVATE } chan_kind_t;

static chan_kind_t chan_kind(const mesh_channel_t *ch)
{
    if (ch == NULL || !ch->enabled) return CHAN_EMPTY;
    if (ch->psk_len == 0) return CHAN_CLEAR;
    /* Length 1 is an INDEX into the published key, not a key — see
     * mesh_key_expand(). Index 0 means encryption off. */
    if (ch->psk_len == 1) return ch->psk[0] == 0 ? CHAN_CLEAR : CHAN_PUBLIC;
    return CHAN_PRIVATE;
}

static const char *chan_kind_text(chan_kind_t k)
{
    switch (k) {
    case CHAN_CLEAR:   return settings_d(D_MESH_CHAN_CLEAR);
    case CHAN_PUBLIC:  return settings_d(D_MESH_CHAN_PUBLIC);
    case CHAN_PRIVATE: return settings_d(D_MESH_CHAN_PRIVATE);
    default:           return settings_d(D_MESH_CHAN_EMPTY);
    }
}

static uint32_t chan_kind_colour(chan_kind_t k)
{
    /* Amber for the published key rather than red: it is the normal, correct
     * setting for the public channel and colouring it as a fault would train
     * people to ignore the colour. Red is for no encryption at all. */
    switch (k) {
    case CHAN_CLEAR:   return 0xe5484d;
    case CHAN_PUBLIC:  return 0xd29922;
    case CHAN_PRIVATE: return 0x3fb950;
    default:           return 0x6e7681;
    }
}

static int s_chan_slot;   /* which slot the detail view is about */

static void chan_forget_cb(lv_event_t *e)
{
    (void)e;
    if (s_chan_slot <= 0 || s_chan_slot >= MESH_CHANNEL_SLOTS) return;
    memset(&s_mesh_cfg.channels[s_chan_slot], 0, sizeof s_mesh_cfg.channels[0]);
    mesh_config_reprepare(&s_mesh_cfg);
    mesh_config_save(&s_mesh_cfg);
    os_view_pop();
}

static void chan_detail_create(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root);
    if (s_chan_slot < 0 || s_chan_slot >= MESH_CHANNEL_SLOTS) return;
    const mesh_channel_t *ch = &s_mesh_cfg.channels[s_chan_slot];
    const chan_kind_t k = chan_kind(ch);

    char buf[64];
    snprintf(buf, sizeof buf, "%d%s", s_chan_slot,
             s_chan_slot == 0 ? "" : "");
    lv_obj_t *r = settings_row(c, settings_d(D_MESH_CHAN_SLOT));
    lv_obj_t *v = lv_label_create(r);
    lv_label_set_text(v, buf);

    r = settings_row(c, settings_d(D_MESH_CHAN_KEY));
    v = lv_label_create(r);
    lv_label_set_text(v, chan_kind_text(k));
    lv_obj_set_style_text_color(v, lv_color_hex(chan_kind_colour(k)), LV_PART_MAIN);

    /* The hash is what the radio actually matches on, and it is the first thing
     * to look at when two nodes cannot hear each other on a channel they both
     * think they have. */
    snprintf(buf, sizeof buf, "0x%02X", ch->hash);
    r = settings_row(c, settings_d(D_MESH_CHAN_HASH));
    v = lv_label_create(r);
    lv_label_set_text(v, buf);

    if (k == CHAN_PUBLIC) radio_note(c, settings_d(D_MESH_CHAN_PUBLIC_NOTE));
    if (k == CHAN_CLEAR)  radio_note(c, settings_d(D_MESH_CHAN_CLEAR_NOTE));

    /* Slot 0 is the primary and cannot be forgotten: a node with no primary
     * channel is a node that talks to nobody, and there is no screen here to
     * build one back from nothing. */
    if (s_chan_slot > 0 && k != CHAN_EMPTY) {
        lv_obj_t *b = lv_button_create(c);
        lv_obj_set_width(b, LV_PCT(100));
        lv_obj_set_style_bg_color(b, lv_color_hex(0x2b1416), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(b, chan_forget_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, settings_d(D_MESH_CHAN_FORGET));
        lv_obj_set_style_text_color(l, lv_color_hex(0xff9d9d), LV_PART_MAIN);
        lv_obj_center(l);
    }
}

static void chan_open_cb(lv_event_t *e)
{
    s_chan_slot = (int)(intptr_t)lv_event_get_user_data(e);
    if (s_chan_slot < 0 || s_chan_slot >= MESH_CHANNEL_SLOTS) return;
    if (chan_kind(&s_mesh_cfg.channels[s_chan_slot]) == CHAN_EMPTY) return;

    static char title[48];
    snprintf(title, sizeof title, "%s",
             mesh_channel_effective_name(&s_mesh_cfg.channels[s_chan_slot]));
    const os_view_t v = {.title = title, .on_create = chan_detail_create};
    os_view_push(&v);
}

/* --- the channel editor ----------------------------------------------------
 *
 * WHY THIS DID NOT EXIST. Channels could only arrive by scanning somebody
 * else's share QR, which is fine for joining a group that already exists and no
 * use at all for starting one -- or for typing in a channel a friend read out
 * over the air. The detail screen was read-only.
 *
 * THE NAME IS THE HARD PART, and the note says so on screen: Meshtastic derives
 * the channel hash from the name, so "Granada" and "granada" are two different
 * channels that will never hear each other. Nothing here can check that for
 * somebody; the most it can do is say it plainly before they type. */
static int        s_ce_slot;
static lv_obj_t  *s_ce_name;
static chan_kind_t s_ce_kind;
static lv_obj_t  *s_ce_chips[3];

static void ce_paint(void)
{
    static const chan_kind_t K[3] = { CHAN_PUBLIC, CHAN_PRIVATE, CHAN_CLEAR };
    for (int i = 0; i < 3; i++) {
        if (!s_ce_chips[i]) continue;
        lv_obj_set_style_bg_color(s_ce_chips[i],
            lv_color_hex(s_ce_kind == K[i] ? 0x1f6feb : 0x21262d), LV_PART_MAIN);
    }
}

static void ce_kind_cb(lv_event_t *e)
{
    s_ce_kind = (chan_kind_t)(intptr_t)lv_event_get_user_data(e);
    ce_paint();
}

static void ce_save_cb(lv_event_t *e)
{
    (void)e;
    if (s_ce_slot < 0 || s_ce_slot >= MESH_CHANNEL_SLOTS) return;
    mesh_channel_t *ch = &s_mesh_cfg.channels[s_ce_slot];

    const char *nm = s_ce_name ? lv_textarea_get_text(s_ce_name) : "";
    snprintf(ch->name, sizeof ch->name, "%s", nm ? nm : "");

    switch (s_ce_kind) {
    case CHAN_PUBLIC:
        /* Length 1 is an INDEX into the published key, not a key. Index 1 is
         * the one every stock node ships with. */
        ch->psk[0] = 1;
        ch->psk_len = 1;
        break;
    case CHAN_CLEAR:
        ch->psk_len = 0;
        break;
    default: {
        /* A key only this device knows until somebody shares it. Generated
         * here rather than typed: a key a person can remember is a key an
         * attacker can guess. */
        for (size_t i = 0; i < 32; i += 4) {
            const uint32_t r = esp_random();
            memcpy(&ch->psk[i], &r, 4);
        }
        ch->psk_len = 32;
        break;
    }
    }
    ch->enabled = true;

    /* The hash and the derived key come from the name and the preset, so they
     * have to be recomputed before anything is saved or transmitted. */
    mesh_config_reprepare(&s_mesh_cfg);
    mesh_config_save(&s_mesh_cfg);
    svc_mesh_reconfigure();
    os_view_pop();
}

static void ce_delete_cb(lv_event_t *e)
{
    (void)e;
    if (s_ce_slot <= 0 || s_ce_slot >= MESH_CHANNEL_SLOTS) return;   /* never slot 0 */
    memset(&s_mesh_cfg.channels[s_ce_slot], 0, sizeof(mesh_channel_t));
    mesh_config_reprepare(&s_mesh_cfg);
    mesh_config_save(&s_mesh_cfg);
    svc_mesh_reconfigure();
    os_view_pop();
}

static lv_obj_t *ce_chip(lv_obj_t *bar, const char *text, chan_kind_t k)
{
    lv_obj_t *b = lv_button_create(bar);
    lv_obj_set_flex_grow(b, 1);
    lv_obj_set_height(b, OS_CHIP_H);
    lv_obj_set_style_radius(b, OS_CHIP_H / 2, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, ce_kind_cb, LV_EVENT_CLICKED, (void *)(intptr_t)k);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, &aether_font_20, LV_PART_MAIN);
    lv_obj_center(l);
    return b;
}

static void chan_edit_create(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root);
    const mesh_channel_t *ch = &s_mesh_cfg.channels[s_ce_slot];

    char slot[24];
    snprintf(slot, sizeof slot, "%d", s_ce_slot);
    settings_info_row(c, settings_d(D_MESH_CHAN_SLOT), slot);

    lv_obj_t *nr = settings_stacked(c, settings_d(D_MESH_CHAN_NAME));
    s_ce_name = lv_textarea_create(nr);
    lv_obj_set_width(s_ce_name, LV_PCT(100));
    lv_textarea_set_one_line(s_ce_name, true);
    lv_textarea_set_max_length(s_ce_name, MESH_CHANNEL_NAME_MAX - 1);
    lv_textarea_set_text(s_ce_name, ch->name);
    os_input_bind(s_ce_name);

    lv_obj_t *kb = lv_obj_create(c);
    lv_obj_set_size(kb, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(kb, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(kb, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(kb, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(kb, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_column(kb, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(kb, LV_FLEX_FLOW_ROW);
    lv_obj_remove_flag(kb, LV_OBJ_FLAG_SCROLLABLE);
    s_ce_chips[0] = ce_chip(kb, settings_d(D_MESH_CHAN_PUBLIC),  CHAN_PUBLIC);
    s_ce_chips[1] = ce_chip(kb, settings_d(D_MESH_CHAN_PRIVATE), CHAN_PRIVATE);
    s_ce_chips[2] = ce_chip(kb, settings_d(D_MESH_CHAN_CLEAR),   CHAN_CLEAR);
    ce_paint();

    settings_hint(c, settings_d(D_MESH_CHAN_NEW_NOTE));

    lv_obj_t *sv = lv_button_create(c);
    lv_obj_set_width(sv, LV_PCT(100));
    lv_obj_set_height(sv, OS_ROW_MIN);
    lv_obj_set_style_bg_color(sv, lv_color_hex(0x1f6feb), LV_PART_MAIN);
    lv_obj_set_style_radius(sv, 10, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(sv, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(sv, ce_save_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_center(lv_label_create(sv));
    lv_label_set_text(lv_obj_get_child(sv, 0), settings_d(D_MESH_CHAN_SAVE));

    /* Slot 0 is the primary: every node has one and a message from a stranger
     * lands on it, so it is emptied by a factory reset and not by a button. */
    if (s_ce_slot > 0 && chan_kind(ch) != CHAN_EMPTY) {
        lv_obj_t *dl = lv_button_create(c);
        lv_obj_set_width(dl, LV_PCT(100));
        lv_obj_set_height(dl, OS_ROW_MIN);
        lv_obj_set_style_bg_color(dl, lv_color_hex(0x5a1e1e), LV_PART_MAIN);
        lv_obj_set_style_radius(dl, 10, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(dl, 0, LV_PART_MAIN);
        lv_obj_set_style_margin_top(dl, 8, LV_PART_MAIN);
        lv_obj_add_event_cb(dl, ce_delete_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_center(lv_label_create(dl));
        lv_label_set_text(lv_obj_get_child(dl, 0), settings_d(D_MESH_CHAN_DELETE));
    }
}

static void chan_edit_open(lv_event_t *e)
{
    s_ce_slot = (int)(intptr_t)lv_event_get_user_data(e);
    s_ce_kind = chan_kind(&s_mesh_cfg.channels[s_ce_slot]);
    if (s_ce_kind == CHAN_EMPTY) s_ce_kind = CHAN_PUBLIC;   /* the usual answer */
    const os_view_t v = {.title = settings_d(D_MESH_CHAN_NEW),
                         .on_create = chan_edit_create};
    os_view_push(&v);
}

static void chan_list_create(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root);
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        const mesh_channel_t *ch = &s_mesh_cfg.channels[i];
        const chan_kind_t k = chan_kind(ch);

        char label[64];
        if (k == CHAN_EMPTY) snprintf(label, sizeof label, "%d", i);
        else snprintf(label, sizeof label, "%d · %s", i,
                      mesh_channel_effective_name(ch));

        lv_obj_t *r = settings_row(c, label);
        lv_obj_t *v = lv_label_create(r);
        /* Slot 0 says "primary" as well as its key kind: it is the one every
         * node has and the one a stranger's message arrives on. */
        if (i == 0 && k != CHAN_EMPTY) {
            char both[64];
            snprintf(both, sizeof both, "%s · %s",
                     settings_d(D_MESH_CHAN_PRIMARY), chan_kind_text(k));
            lv_label_set_text(v, both);
        } else {
            lv_label_set_text(v, chan_kind_text(k));
        }
        lv_obj_set_style_text_color(v, lv_color_hex(chan_kind_colour(k)), LV_PART_MAIN);
        lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
        if (k != CHAN_EMPTY) {
            lv_obj_add_event_cb(r, chan_open_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        } else {
            /* An empty slot is the "add" button. A separate one would have to
             * pick the slot itself, and the slot is the thing being chosen. */
            lv_obj_add_event_cb(r, chan_edit_open, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        }
    }
}

static void chan_list_open(lv_event_t *e)
{
    (void)e;
    const os_view_t v = {.title = settings_d(D_MESH_CHANS), .on_create = chan_list_create};
    os_view_push(&v);
}

/* THE FIELD DIAGNOSTIC FOR M2.
 *
 * There is no console on this device -- the USB port strands the chip in
 * download mode -- so if the radio's state is not on screen it is not knowable.
 * The GNSS spent days being reasoned about from two layers above the wire; this
 * is the same information one layer down, and it is what a first field test
 * reads.
 *
 * Five rows and a sentence, repainted once a second because the only thing
 * moving is a counter and watching it move IS the test. */
static lv_obj_t   *s_rr_radio, *s_rr_tuned, *s_rr_mod, *s_rr_pkts,
                  *s_rr_other, *s_rr_sig;
static lv_timer_t *s_rr_timer;

static void radio_row_paint(void)
{
    if (!s_rr_radio) return;

    svc_mesh_stats_t st;
    svc_mesh_stats(&st);

    lv_label_set_text(s_rr_radio,
        st.configured ? st.radio
      : os_radio_on(OS_RADIO_MESH) ? settings_d(D_MESH_RADIO_NONE)
                                   : settings_d(D_MESH_RADIO_OFF));
    lv_obj_set_style_text_color(s_rr_radio,
        lv_color_hex(st.configured ? 0x2f9e44 : 0x8a949e), LV_PART_MAIN);

    char v[72];
    if (st.configured) {
        /* Hz with three decimals of MHz: 869.619, not 869.6, because the whole
         * point of SFNarrow is which slot it sits in. */
        snprintf(v, sizeof v, "%s  ·  %lu.%03lu MHz", st.preset,
                 (unsigned long)(st.freq_hz / 1000000u),
                 (unsigned long)((st.freq_hz % 1000000u) / 1000u));
    } else {
        snprintf(v, sizeof v, "-");
    }
    lv_label_set_text(s_rr_tuned, v);

    if (st.configured) {
        snprintf(v, sizeof v, "%lu.%lu kHz  ·  SF%u  ·  CR4/%u",
                 (unsigned long)(st.bandwidth_hz / 1000u),
                 (unsigned long)((st.bandwidth_hz % 1000u) / 100u),
                 st.spread_factor, st.coding_rate);
    } else {
        snprintf(v, sizeof v, "-");
    }
    lv_label_set_text(s_rr_mod, v);

    snprintf(v, sizeof v, "%lu", (unsigned long)st.heard);
    lv_label_set_text(s_rr_pkts, v);
    lv_obj_set_style_text_color(s_rr_pkts,
        lv_color_hex(st.heard > 0 ? 0x2f9e44 : 0x7d8590), LV_PART_MAIN);

    snprintf(v, sizeof v, "%lu", (unsigned long)st.malformed);
    lv_label_set_text(s_rr_other, v);

    if (st.last_heard_us > 0) {
        const long ago = (long)((esp_timer_get_time() - st.last_heard_us) / 1000000);
        snprintf(v, sizeof v, "%d dBm  ·  SNR %.1f dB  ·  %ld s",
                 st.last_rssi, (double)st.last_snr, ago);
    } else {
        snprintf(v, sizeof v, "%s", settings_d(D_MESH_NOTHING));
    }
    lv_label_set_text(s_rr_sig, v);
}

static void radio_row_tick(lv_timer_t *t) { (void)t; radio_row_paint(); }

/* THE ANTENNA, AND WHY IT IS NOT A SETTING.
 *
 * The SKY13453 picks between the antenna soldered to the board and the MMCX
 * socket. On-board is chosen again every time the radio comes up, because
 * transmitting into an empty socket is what damages a power amplifier -- so
 * this control is a session choice with no NVS behind it, and unplugging the
 * antenna and rebooting always lands somewhere safe.
 *
 * Issue 205 on the wadamesh tracker asks for exactly this as an indicator; the
 * chips ARE the indicator, because a control that shows its own state needs no
 * second widget agreeing with it. */
static lv_obj_t *s_ant_int, *s_ant_ext;

static void ant_paint(void)
{
    if (!s_ant_int || !s_ant_ext) return;
    const bool ext = (board_lora_antenna() == BOARD_ANT_EXTERNAL);
    lv_obj_set_style_bg_color(s_ant_int, lv_color_hex(ext ? 0x21262d : 0x1f6feb), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_ant_ext, lv_color_hex(ext ? 0x1f6feb : 0x21262d), LV_PART_MAIN);
}

static void ant_cb(lv_event_t *e)
{
    board_lora_set_antenna((board_lora_ant_t)(intptr_t)lv_event_get_user_data(e));
    ant_paint();
}

/* The one deliberate transmission in Settings. Confirmed on the button itself
 * rather than in a toast: it is where the eye already is. */
static void announce_cb(lv_event_t *e)
{
    lv_obj_t *btn = lv_event_get_target(e);
    lv_obj_t *l = lv_obj_get_child(btn, 0);
    if (svc_mesh_announce() == SVC_MESH_TX_OK) {
        if (l) lv_label_set_text(l, settings_d(D_MESH_ANNOUNCE_OK));
    } else if (l) {
        lv_label_set_text(l, settings_d(D_MESH_RADIO_OFF));
    }
}

static lv_obj_t *ant_chip(lv_obj_t *bar, const char *text, board_lora_ant_t which)
{
    lv_obj_t *b = lv_button_create(bar);
    lv_obj_set_height(b, OS_CHIP_H);
    lv_obj_set_ext_click_area(b, OS_CHIP_EXT);
    lv_obj_set_style_radius(b, OS_CHIP_H / 2, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(b, 16, LV_PART_MAIN);
    lv_obj_add_event_cb(b, ant_cb, LV_EVENT_CLICKED, (void *)(intptr_t)which);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_center(l);
    return b;
}

static void radio_row_gone(lv_event_t *e)
{
    (void)e;
    s_rr_radio = s_rr_tuned = s_rr_mod = s_rr_pkts = s_rr_other = s_rr_sig = NULL;
    s_ant_int = s_ant_ext = NULL;
    if (s_rr_timer) { lv_timer_delete(s_rr_timer); s_rr_timer = NULL; }
}

/* settings_info_row() draws its value and forgets it; this needs the label
 * back so a timer can keep writing to it. */
static lv_obj_t *live_row(lv_obj_t *c, const char *k)
{
    lv_obj_t *r = settings_row(c, k);
    lv_obj_t *val = lv_label_create(r);
    lv_label_set_text(val, "-");
    lv_obj_set_style_text_color(val, lv_color_hex(0x7d8590), LV_PART_MAIN);
    return val;
}

void settings_mesh_detail(lv_obj_t *root)
{
    mesh_detail_forget();
    lv_obj_add_event_cb(root, mesh_detail_gone, LV_EVENT_DELETE, NULL);

    lv_obj_t *c = settings_detail_root(root);
    radio_switch(c, D_MESH_BG, OS_RADIO_MESH, settings_rd_mesh);

    /* Before the identity, because "is it hearing anything" comes before "what
     * am I called". */
    s_rr_radio = live_row(c, settings_d(D_MESH_RADIO));
    s_rr_tuned = live_row(c, settings_d(D_MESH_TUNED));
    s_rr_mod   = live_row(c, settings_d(D_MESH_MOD));
    s_rr_pkts  = live_row(c, settings_d(D_MESH_PKTS));
    s_rr_other = live_row(c, settings_d(D_MESH_PKTS_OTHER));
    s_rr_sig   = live_row(c, settings_d(D_MESH_LASTSIG));
    settings_hint(c, settings_d(D_MESH_RADIO_NOTE));

    lv_obj_t *al = lv_label_create(c);
    lv_label_set_text(al, settings_d(D_MESH_ANT));
    lv_obj_set_style_text_color(al, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    lv_obj_set_style_pad_top(al, 8, LV_PART_MAIN);

    lv_obj_t *ab = lv_obj_create(c);
    lv_obj_set_size(ab, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(ab, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(ab, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(ab, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(ab, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_column(ab, OS_CHIP_GAP, LV_PART_MAIN);
    lv_obj_set_flex_flow(ab, LV_FLEX_FLOW_ROW);
    lv_obj_remove_flag(ab, LV_OBJ_FLAG_SCROLLABLE);
    s_ant_int = ant_chip(ab, settings_d(D_MESH_ANT_INT), BOARD_ANT_INTERNAL);
    s_ant_ext = ant_chip(ab, settings_d(D_MESH_ANT_EXT), BOARD_ANT_EXTERNAL);
    ant_paint();
    settings_hint(c, settings_d(D_MESH_ANT_NOTE));

    lv_obj_t *anb = lv_button_create(c);
    lv_obj_set_width(anb, LV_PCT(100));
    lv_obj_set_height(anb, OS_ROW_MIN);
    lv_obj_set_style_bg_color(anb, lv_color_hex(0x1f3b63), LV_PART_MAIN);
    lv_obj_set_style_radius(anb, 10, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(anb, 0, LV_PART_MAIN);
    lv_obj_set_style_margin_top(anb, 8, LV_PART_MAIN);
    lv_obj_add_event_cb(anb, announce_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *anl = lv_label_create(anb);
    lv_label_set_text(anl, settings_d(D_MESH_ANNOUNCE));
    lv_obj_center(anl);
    settings_hint(c, settings_d(D_MESH_ANNOUNCE_NOTE));
    lv_obj_add_event_cb(s_rr_radio, radio_row_gone, LV_EVENT_DELETE, NULL);
    radio_row_paint();
    s_rr_timer = lv_timer_create(radio_row_tick, 1000, NULL);

    mesh_config_load(&s_mesh_cfg);

    /* Identity, adopted from the MAC the first time this screen is opened and
     * then never again — the number is what everyone else's node list is keyed
     * on. Written back immediately, so it survives even if nothing else here is
     * touched. */
    uint8_t mac[6];
    if (board_mac(mac) && mesh_config_adopt_identity(&s_mesh_cfg, mac)) {
        mesh_config_save(&s_mesh_cfg);
    }

    char idbuf[16];
    if (s_mesh_cfg.node_num != 0) {
        /* "!7c3d19af" — Meshtastic's own presentation, so it can be read out
         * loud against another node's screen. */
        snprintf(idbuf, sizeof idbuf, "!%08x", (unsigned)s_mesh_cfg.node_num);
    } else {
        snprintf(idbuf, sizeof idbuf, "%s", settings_d(D_MESH_NOID));
    }
    settings_info_row(c, settings_d(D_MESH_ID), idbuf);

    /* Both names, and both editable. They travel over the air — every node in
     * range keeps them in its list — so they are the one part of this screen
     * that other people read. The short one is what fits beside a node on a
     * map, which is why it exists at all and why it is capped so tightly. */
    lv_obj_t *lr = settings_row(c, settings_d(D_MESH_LONG));
    s_mesh_long = lv_textarea_create(lr);
    lv_obj_set_width(s_mesh_long, 190);
    lv_textarea_set_one_line(s_mesh_long, true);
    lv_textarea_set_max_length(s_mesh_long, MESH_LONG_NAME_MAX - 1);
    lv_textarea_set_text(s_mesh_long, s_mesh_cfg.long_name);
    os_input_bind(s_mesh_long);

    lv_obj_t *sr = settings_row(c, settings_d(D_MESH_SHORT));
    s_mesh_short = lv_textarea_create(sr);
    lv_obj_set_width(s_mesh_short, 90);
    lv_textarea_set_one_line(s_mesh_short, true);
    lv_textarea_set_max_length(s_mesh_short, MESH_SHORT_NAME_MAX - 1);
    lv_textarea_set_text(s_mesh_short, s_mesh_cfg.short_name);
    os_input_bind(s_mesh_short);

    /* Saved when the field loses focus rather than behind a button: every other
     * control on this screen writes through, and one that needed a separate
     * Save would be the only place a change could be silently lost. */
    lv_obj_add_event_cb(s_mesh_long, mesh_name_cb, LV_EVENT_DEFOCUSED, NULL);
    lv_obj_add_event_cb(s_mesh_short, mesh_name_cb, LV_EVENT_DEFOCUSED, NULL);

    s_mesh_name_note = lv_label_create(c);
    lv_label_set_long_mode(s_mesh_name_note, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_mesh_name_note, LV_PCT(100));
    lv_label_set_text(s_mesh_name_note, settings_d(D_MESH_NAME_NOTE));
    lv_obj_set_style_text_color(s_mesh_name_note, lv_color_hex(0x7d8590), LV_PART_MAIN);

    /* Region is a label, not a control: the preset table, its slot arithmetic
     * and the 250 kHz span it is checked against are all EU868. Offering a
     * dropdown with one entry would imply the others were coming. */
    settings_info_row(c, settings_d(D_MESH_REGION), "EU 868");

    lv_obj_t *pr = settings_row(c, settings_d(D_MESH_PRESET));
    lv_obj_t *dd = lv_dropdown_create(pr);
    lv_obj_set_width(dd, 130);
    char opts[192];
    size_t o = 0;
    for (size_t i = 0; i < mesh_preset_count && o < sizeof opts; i++) {
        o += (size_t)snprintf(opts + o, sizeof opts - o, "%s%s",
                              i ? "\n" : "", mesh_presets[i].name);
    }
    lv_dropdown_set_options(dd, opts);
    for (size_t i = 0; i < mesh_preset_count; i++) {
        if (strcmp(mesh_presets[i].name, s_mesh_cfg.preset) == 0) {
            lv_dropdown_set_selected(dd, (uint32_t)i);
            break;
        }
    }
    lv_obj_add_event_cb(dd, mesh_preset_cb, LV_EVENT_VALUE_CHANGED, NULL);

    s_mesh_params = lv_label_create(c);
    lv_obj_set_style_text_color(s_mesh_params, lv_color_hex(0x6e7681), 0);
    lv_obj_set_width(s_mesh_params, LV_PCT(100));
    lv_label_set_long_mode(s_mesh_params, LV_LABEL_LONG_WRAP);
    mesh_params_refresh();

    lv_obj_t *hr = settings_row(c, settings_d(D_MESH_HOPS));
    lv_obj_t *hd = lv_dropdown_create(hr);
    lv_obj_set_width(hd, 90);
    lv_dropdown_set_options(hd, "0\n1\n2\n3\n4\n5\n6\n7");
    lv_dropdown_set_selected(hd, s_mesh_cfg.hop_limit);
    lv_obj_add_event_cb(hd, mesh_hops_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *tr = settings_row(c, settings_d(D_MESH_TX));
    lv_obj_t *tv = lv_label_create(tr);
    char v[16];
    snprintf(v, sizeof v, "%d dBm", s_mesh_cfg.tx_power_dbm);
    lv_label_set_text(tv, v);
    lv_obj_t *ts = lv_slider_create(c);
    lv_obj_set_width(ts, LV_PCT(100));
    /* The floor is where a LoRa link stops being useful; the ceiling is the
     * PA, not the regulation. */
    lv_slider_set_range(ts, 0, 22);
    lv_slider_set_value(ts, s_mesh_cfg.tx_power_dbm, LV_ANIM_OFF);
    lv_obj_add_event_cb(ts, mesh_tx_cb, LV_EVENT_VALUE_CHANGED, tv);
    radio_note(c, settings_d(D_MESH_TX_NOTE));

    lv_obj_t *rr = settings_row(c, settings_d(D_MESH_ROLE));
    lv_obj_t *rd = lv_dropdown_create(rr);
    lv_obj_set_width(rd, 160);
    char ropts[128];
    snprintf(ropts, sizeof ropts, "%s\n%s", settings_d(D_MESH_ROLE_CLIENT),
             settings_d(D_MESH_ROLE_MUTE));
    lv_dropdown_set_options(rd, ropts);
    lv_dropdown_set_selected(rd, s_mesh_cfg.role == MESH_ROLE_CLIENT_MUTE ? 1 : 0);
    lv_obj_add_event_cb(rd, mesh_role_cb, LV_EVENT_VALUE_CHANGED, NULL);
    radio_note(c, settings_d(D_MESH_ROLE_NOTE));

    /* Position, last and off. §6 of the analysis: a choice with a stated
     * consequence, never a side effect of anything else. */
    lv_obj_t *pw = settings_row(c, settings_d(D_MESH_POS));
    lv_obj_t *psw = lv_switch_create(pw);
    if (s_mesh_cfg.position_enabled) lv_obj_add_state(psw, LV_STATE_CHECKED);

    lv_obj_t *pp = settings_row(c, settings_d(D_MESH_POS_PREC));
    s_mesh_prec = lv_dropdown_create(pp);
    lv_obj_set_width(s_mesh_prec, 150);
    /* The consequence in metres, not the mechanism in bits. Built from
     * mesh_position_bucket_cm() so the labels cannot drift from what the
     * truncation actually does. */
    char popts[192];
    size_t po = 0;
    for (int i = 0; i < MESH_PREC_COUNT; i++) {
        char one[32];
        prec_label(one, sizeof one, MESH_PREC_BITS[i]);
        po += (size_t)snprintf(popts + po, sizeof popts - po, "%s%s",
                               i ? "\n" : "", one);
    }
    lv_dropdown_set_options(s_mesh_prec, popts);
    lv_dropdown_set_selected(s_mesh_prec, prec_index(s_mesh_cfg.position_precision));
    lv_obj_add_event_cb(s_mesh_prec, mesh_prec_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(psw, mesh_pos_cb, LV_EVENT_VALUE_CHANGED, NULL);
    /* No sync here: two of the three controls it greys out do not exist yet.
     * The call after the last of them is the one that can tell the truth. */
    radio_note(c, settings_d(D_MESH_POS_NOTE));

    /* When to send it. The plain timer, then movement on top of it. */
    lv_obj_t *er = settings_row(c, settings_d(D_MESH_POS_EVERY));
    s_mesh_every = lv_dropdown_create(er);
    lv_obj_set_width(s_mesh_every, 110);
    lv_dropdown_set_options(s_mesh_every, "15 min\n30 min\n1 h\n2 h\n4 h");
    lv_dropdown_set_selected(s_mesh_every, every_index(s_mesh_cfg.position_interval_s));
    lv_obj_add_event_cb(s_mesh_every, mesh_every_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *mr = settings_row(c, settings_d(D_MESH_POS_MOVE));
    s_mesh_smart = lv_switch_create(mr);
    if (s_mesh_cfg.position_smart) lv_obj_add_state(s_mesh_smart, LV_STATE_CHECKED);
    lv_obj_add_event_cb(s_mesh_smart, mesh_smart_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *dr = settings_row(c, settings_d(D_MESH_POS_DIST));
    s_mesh_dist = lv_dropdown_create(dr);
    lv_obj_set_width(s_mesh_dist, 110);
    lv_dropdown_set_options(s_mesh_dist, "50 m\n100 m\n250 m\n500 m\n1 km");
    lv_dropdown_set_selected(s_mesh_dist, dist_index(s_mesh_cfg.position_min_distance_m));
    lv_obj_add_event_cb(s_mesh_dist, mesh_dist_cb, LV_EVENT_VALUE_CHANGED, NULL);
    mesh_pos_sync();
    radio_note(c, settings_d(D_MESH_POS_MOVE_NOTE));

    /* The channels themselves, before the sharing buttons that add to them. */
    lv_obj_t *cr2 = settings_row(c, settings_d(D_MESH_CHANS));
    lv_obj_add_flag(cr2, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(cr2, chan_list_open, LV_EVENT_CLICKED, NULL);
    lv_obj_t *cch = lv_label_create(cr2);
    {
        int n = 0;
        for (int i = 0; i < MESH_CHANNEL_SLOTS; i++)
            if (chan_kind(&s_mesh_cfg.channels[i]) != CHAN_EMPTY) n++;
        char cnt[16];
        snprintf(cnt, sizeof cnt, "%d", n);
        lv_label_set_text(cch, cnt);
    }
    lv_obj_set_style_text_color(cch, lv_color_hex(0x6e7681), LV_PART_MAIN);

    /* Sharing, and the mode is the choice. Only the sender knows whether they
     * meant "join my channel" or "take my whole configuration", so both are
     * offered rather than one being guessed at. */
    lv_obj_t *sh = settings_row(c, settings_d(D_MESH_SHARE));
    lv_obj_t *sb = lv_button_create(sh);
    lv_label_set_text(lv_label_create(sb), settings_d(D_MESH_SHARE_ADD));
    lv_obj_add_event_cb(sb, mesh_share_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)1);
    lv_obj_t *rb = lv_button_create(sh);
    lv_label_set_text(lv_label_create(rb), settings_d(D_MESH_SHARE));
    lv_obj_add_event_cb(rb, mesh_share_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)0);
    radio_note(c, settings_d(D_MESH_SHARE_NOTE));

    radio_note(c, settings_d(D_MESH_NOTE));
    settings_mirror_start(c);
}

