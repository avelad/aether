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
#include "os_codeinfo.h"
#include "os_clipboard.h"
#include "scan_table.h"
#include <time.h>

#include "net_creds.h"
#include "svc_net.h"
#include "svc_scan.h"
#include "board.h"
#include "mesh_config.h"
#include "mesh_msgs.h"
#include "os_notify.h"
#include "esp_random.h"
#include "svc_mesh.h"
#include "app_settings.h"
#include "esp_timer.h"
#include "mesh_position.h"
#include "mesh_url.h"
#include "mesh_presets.h"
#include "mesh_phy.h"
#include "esp_attr.h"

#ifndef AETHER_SIM
#include "sdkconfig.h"
#endif

/* The firmware compiles the SKY13453 selector only for V1. The simulator
 * retains both layouts so AETHER_SIM_BOARD can exercise their visibility. */
#if defined(AETHER_SIM) || \
    (defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4) && \
     !defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2))
#define SETTINGS_HAS_ANTENNA_SELECTOR 1
#else
#define SETTINGS_HAS_ANTENNA_SELECTOR 0
#endif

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
    lv_label_set_long_mode(n, LV_LABEL_LONG_MODE_WRAP);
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
 * Three screens and not one, in this order for a reason WIFI §3.1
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
    /* Somebody else's join is not a reason to redraw this one -- see wj_build().
     * Without this, connecting to one network rebuilt the form of any other that
     * happened to be open, under whatever was being typed into it. */
    if (j.ssid[0] && strcmp(j.ssid, s_wj_ssid) != 0) return;
    /* Only when the phase actually moves. Rebuilding every tick would delete
     * the password field under the finger, which is the bug the BLE list
     * already learned the hard way. */
    if (j.state != last) { last = j.state; wj_rebuild(); }
}

/* WHAT THE BOX MEANS, and why it is stored the moment it moves rather than on
 * the way out. A person who ticks it and then walks away without joining has
 * still said what they want for next time; making it depend on a successful
 * join would silently discard the setting exactly when the network was out of
 * range, which is when it matters most. */
static void wj_auto_cb(lv_event_t *e)
{
    const bool on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    /* An unsaved network has nowhere to keep it, so it is remembered first --
     * with whatever has been typed so far, which is what wj_join_cb() would
     * have saved anyway. */
    if (net_creds_find(s_wj_ssid) == NULL) {
        const char *pass  = s_wj_pass  ? lv_textarea_get_text(s_wj_pass)  : "";
        const char *ident = s_wj_ident ? lv_textarea_get_text(s_wj_ident) : "";
        const char *user  = s_wj_user  ? lv_textarea_get_text(s_wj_user)  : "";
        net_creds_put(s_wj_ssid, pass, ident, user, (uint32_t)time(NULL));
    }
    net_creds_set_auto(s_wj_ssid, on);
    net_creds_save();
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
    case NET_JOIN_SWITCHING:
        /* A rejoin looks identical to a join from here, and it is not: nobody
         * on this screen started it. Saying so is the difference between a
         * device that explains itself and one that appears to act on its own. */
        return settings_d(svc_net_wifi_autojoining() ? D_WJ_AUTOJOIN : D_WJ_SWITCHING);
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

/* IN THE SAME CARD AS THE PASSWORD, AND ABOVE THE BUTTON. It is part of setting
 * the network up, not something done to it afterwards, and a switch placed
 * under the green button reads as applying to the join that has already
 * happened. The note goes below the button with the other notes.
 *
 * On both forms: an open network is still a network somebody may want rejoined,
 * and leaving the choice off that path would make the setting depend on whether
 * the café has a password. */
static void wj_auto_row(lv_obj_t *card)
{
    lv_obj_t *row = settings_row(card, settings_d(D_WJ_AUTO));
    lv_obj_t *sw = lv_switch_create(row);
    if (net_creds_auto(s_wj_ssid)) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, wj_auto_cb, LV_EVENT_VALUE_CHANGED, NULL);
}

static void wj_build(lv_obj_t *parent)
{
    net_join_t j;
    svc_net_wifi_join_state(&j);

    /* THE JOIN STATE IS THE RADIO'S, THIS SCREEN IS ONE NETWORK'S, and until
     * now this read the first as though it were the second. Tapping a network
     * while connected to a different one showed that OTHER network's address
     * and a disconnect button, on a screen titled with the one you had just
     * asked for. There is one radio, so a join that is not about this SSID is
     * not this screen's business: it draws its form and lets the radio be. */
    if (j.ssid[0] && strcmp(j.ssid, s_wj_ssid) != 0) {
        j.state = NET_JOIN_IDLE;
        j.err   = NET_ERR_NONE;
    }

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
        lv_obj_set_scrollable(box, false);
        lv_obj_set_flex_flow(box, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);

        lv_obj_t *sp = lv_spinner_create(box);
        lv_obj_set_size(sp, 40, 40);

        lv_obj_t *l = lv_label_create(parent);
        lv_label_set_text(l, wj_phase_text(j.state));
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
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
        wj_auto_row(settings_card(parent));
        lv_obj_t *ob = lv_button_create(parent);
        lv_obj_set_width(ob, LV_PCT(100));
        lv_obj_set_style_bg_color(ob, lv_color_hex(0x238636), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(ob, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(ob, wj_join_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *obl = lv_label_create(ob);
        lv_label_set_text(obl, settings_d(D_WJ_JOIN));
        lv_obj_center(obl);
        radio_note(parent, settings_d(D_WJ_AUTO_NOTE));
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

    wj_auto_row(c);

    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_width(b, LV_PCT(100));
    lv_obj_set_style_bg_color(b, lv_color_hex(0x238636), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, wj_join_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bl = lv_label_create(b);
    lv_label_set_text(bl, settings_d(D_WJ_JOIN));
    lv_obj_center(bl);

    /* Said where the password is typed, not in a manual. */
    radio_note(parent, settings_d(D_WJ_AUTO_NOTE));
    if (s_wj_cred == SCAN_CRED_ENTERPRISE) radio_note(parent, settings_d(D_WJ_ENT_NOTE));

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

void app_settings_open_wifi_join(const char *ssid, int cred)
{
    snprintf(s_wj_ssid, sizeof s_wj_ssid, "%s", ssid ? ssid : "");
    s_wj_cred = (cred == 2) ? SCAN_CRED_ENTERPRISE
              : (cred == 1) ? SCAN_CRED_PSK
                            : SCAN_CRED_NONE;
    s_wj_open = (cred == 0);

    net_creds_load();
    const net_cred_t *saved = net_creds_find(s_wj_ssid);
    snprintf(s_wj_typed, sizeof s_wj_typed, "%s", saved ? saved->password : "");
    s_wj_ident_txt[0] = s_wj_user_txt[0] = '\0';

    const os_view_t v = {.on_create = wj_create, .on_destroy = wj_destroy};
    os_view_push(&v);
}

/* THE WARNING SCREEN IS GONE, AND ON PURPOSE.
 *
 * There used to be a whole screen between a network and its password, naming
 * at length what joining costs, with a Continue button. It was the fourth
 * screen in a flow to type one password, and a full-screen warning standing
 * between somebody and the thing they just asked for is how people learn to
 * tap through warnings without reading them.
 *
 * The cost is smaller than that screen claimed, too: a station stops the Wi-Fi
 * survey and nothing else -- Bluetooth carries on beside it. What is left of
 * it is on the Wi-Fi screen's own note, where it can be read at leisure.
 *
 * wifi_join_open() is what the network rows call now -- it sets up what the
 * form needs and pushes it directly. */
static void wifi_join_open(const scan_net_t *n)
{
    if (n == NULL) return;
    snprintf(s_wj_ssid, sizeof s_wj_ssid, "%s", n->ssid);
    s_wj_cred = scan_auth_credentials((scan_auth_t)n->auth);
    s_wj_open = scan_auth_is_open((scan_auth_t)n->auth);

    /* A network joined before comes back with its password already in the
     * field. Remembering the password and remembering to CONNECT are different
     * promises: the first is kept for every saved network, the second only for
     * the ones whose switch was turned on. */
    net_creds_load();
    const net_cred_t *saved = net_creds_find(s_wj_ssid);
    if (saved != NULL) {
        snprintf(s_wj_typed, sizeof s_wj_typed, "%s", saved->password);
        snprintf(s_wj_ident_txt, sizeof s_wj_ident_txt, "%s", saved->identity);
        snprintf(s_wj_user_txt, sizeof s_wj_user_txt, "%s", saved->username);
    } else {
        s_wj_typed[0] = s_wj_ident_txt[0] = s_wj_user_txt[0] = '\0';
    }
    const os_view_t v = {.on_create = wj_create, .on_destroy = wj_destroy};
    os_view_push(&v);
}

static void net_info_create(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root);
    const scan_net_t *n = net_selected();
    if (!n) { settings_info_row(c, settings_d(D_SIGNAL), "—"); return; }
    /* Both the share code and the forget button below work off this. */
    snprintf(s_wj_ssid, sizeof s_wj_ssid, "%s", n->ssid);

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
    lv_obj_set_scrollable(sp, false);
    lv_obj_set_clickable(sp, false);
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
    if (scan_auth_is_open((scan_auth_t)n->auth)) lv_obj_set_hidden(s_pass, true);

    lv_obj_t *sb = lv_button_create(sc);
    lv_obj_set_width(sb, LV_PCT(100));
    lv_obj_set_style_bg_color(sb, lv_color_hex(0x1f6feb), LV_PART_MAIN);
    lv_obj_set_style_radius(sb, 10, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(sb, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(sb, share_net_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *sbl = lv_label_create(sb);
    lv_label_set_text(sbl, settings_d(D_SHARE_QR));
    lv_obj_center(sbl);

    /* NO JOIN BUTTON HERE ANY MORE. Tapping the network's own row is what
     * joins it; this screen is reached through the (i) beside that row, and it
     * is for the things you go looking for -- the BSSID, how long it has been
     * heard, whether to forget it. Two buttons called "join" on two screens was
     * one of the reasons the flow needed four of them.
     *
     * Forgetting lives here rather than in the password form, which is where it
     * used to be: forgetting a network by pretending to join it again is not a
     * path anybody would guess. */
    if (net_creds_find(n->ssid) != NULL) {
        lv_obj_t *fb = lv_button_create(root);
        lv_obj_set_width(fb, LV_PCT(100));
        lv_obj_set_style_bg_opa(fb, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(fb, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(fb, wj_forget_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *fl = lv_label_create(fb);
        lv_label_set_text(fl, settings_d(D_WJ_FORGET));
        lv_obj_set_style_text_color(fl, lv_color_hex(0xff9d9d), LV_PART_MAIN);
        lv_obj_center(fl);
    }

    /* No radio: say so, rather than leave somebody tapping rows that lead to a
     * password field with nothing behind it. */
    if (!svc_net_wifi_available()) radio_note(root, settings_d(D_WJ_NOBACKEND));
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

/* TAPPING A NETWORK JOINS IT. That is the whole change: the row used to lead to
 * seven rows of detail with a join button under them, so the two most common
 * things -- "connect to this" and "what is this" -- cost the same four taps and
 * the rarer one came first. */
static void net_clicked(lv_event_t *e)
{
    const scan_net_t *n = lv_event_get_user_data(e);
    memcpy(s_net_bssid, n->bssid, 6);
    os_haptic_tick();
    wifi_join_open(n);
}

/* ...and the (i) is where the detail went. Its own button, because a row that
 * does two things needs two targets, and because LV_EVENT_CLICKED on a child
 * does not reach the parent -- which is what keeps this from also joining. */
static void net_info_clicked(lv_event_t *e)
{
    const scan_net_t *n = lv_event_get_user_data(e);
    memcpy(s_net_bssid, n->bssid, 6);
    os_haptic_tick();
    os_view_t vw = { .on_create = net_info_create };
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
    lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);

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

    /* THE DETAIL, BEHIND ITS OWN TARGET. A real button and not a label: §2's
     * floor is 48 dp of finger and an (i) glyph is nine, so the hit area is the
     * button's and the glyph merely sits in it. */
    lv_obj_t *info = lv_button_create(r);
    lv_obj_set_size(info, OS_ROW_MIN, OS_ROW_MIN);
    lv_obj_set_style_bg_opa(info, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(info, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(info, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(info, net_info_clicked, LV_EVENT_CLICKED, (void *)n);
    lv_obj_t *il = lv_label_create(info);
    /* The info glyph, not the gear LVGL ships as SYMBOL_SETTINGS -- a cog on a
     * network row reads as "configure this network", which is not what is
     * behind it. Blue because that is the colour every other tappable piece of
     * text on these screens uses. */
    lv_label_set_text(il, AETHER_SYM_INFO);
    lv_obj_set_style_text_font(il, &aether_icons_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(il, lv_color_hex(0x4c8dff), LV_PART_MAIN);
    lv_obj_center(il);
}

/* THE ORDER THE SCANNER HEARD THEM IN IS NOT AN ORDER.
 *
 * The table is in first-seen order, which reshuffles as beacons arrive: the row
 * somebody was reaching for moves while their thumb is in the air. And two
 * access points with the same name -- every mesh router sold -- appeared twice,
 * which reads as a bug.
 *
 * So: one entry per SSID keeping the strongest, saved networks first, then by
 * signal. Saved first because they are the ones anybody is actually going to
 * tap, and because "which of these does this device already know" had no answer
 * anywhere before now.
 *
 * `*known_out` is how many of the returned rows are saved ones, so the caller
 * can put a heading between the two groups. Returns how many were written. */
static int net_list(const scan_net_t **out, int cap, int *known_out)
{
    const scan_net_table_t *t = svc_scan_networks();
    net_creds_load();

    int n = 0;
    for (size_t i = 0; i < t->n && n < cap; i++) {
        const scan_net_t *e = &t->e[i];

        /* Same name, one row, strongest wins. A hidden network has no name to
         * merge on, so every one of them stands alone -- which is right: they
         * are told apart by BSSID and nothing else. */
        if (e->ssid[0]) {
            int dup = -1;
            for (int j = 0; j < n; j++)
                if (strcmp(out[j]->ssid, e->ssid) == 0) { dup = j; break; }
            if (dup >= 0) {
                if (e->rssi.value > out[dup]->rssi.value) out[dup] = e;
                continue;
            }
        }
        out[n++] = e;
    }

    /* Insertion sort: saved before unsaved, then strongest first. Twenty-four
     * rows at most, on a list rebuilt when a screen opens -- the simple one is
     * the right one, and a comparator with a hidden qsort context is not. */
    for (int i = 1; i < n; i++) {
        const scan_net_t *v = out[i];
        const bool v_known = net_creds_find(v->ssid) != NULL;
        int j = i - 1;
        while (j >= 0) {
            const bool j_known = net_creds_find(out[j]->ssid) != NULL;
            const bool worse = (j_known != v_known) ? (!j_known && v_known)
                                                    : (out[j]->rssi.value < v->rssi.value);
            if (!worse) break;
            out[j + 1] = out[j];
            j--;
        }
        out[j + 1] = v;
    }

    int known = 0;
    while (known < n && net_creds_find(out[known]->ssid) != NULL) known++;
    if (known_out) *known_out = known;
    return n;
}

/* --- Wi-Fi: the radio, the network it is on, and the ones it is not --------
 *
 * REWRITTEN AROUND THE CONNECTION. This used to be the radio switch followed
 * straight by a list of everything in earshot, from when joining was not
 * possible: the network you were actually on had nowhere to be, its address had
 * nowhere to be, and forgetting one could only be reached through the password
 * form -- which is to say, by pretending to join it again.
 *
 * THE CARD IS ALWAYS THERE, connected or not, and its values are rewritten on a
 * timer rather than the card being rebuilt. That is what lets the screen follow
 * somebody walking out of range without the rows jumping under their thumb. */
static lv_obj_t *s_w_ssid, *s_w_link, *s_w_state, *s_w_ip, *s_w_mask, *s_w_gw, *s_w_dns;
static lv_obj_t *s_w_auto_row, *s_w_forget, *s_w_disc;
static lv_timer_t *s_w_tick;
static char s_w_ssid_txt[NET_SSID_MAX];

static void w_auto_cb(lv_event_t *e)
{
    if (s_w_ssid_txt[0] == '\0') return;
    net_creds_set_auto(s_w_ssid_txt,
                       lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
    net_creds_save();
}

static void w_forget_cb(lv_event_t *e)
{
    (void)e;
    if (s_w_ssid_txt[0] == '\0') return;
    /* Disconnect first: forgetting the network you are on and staying on it is
     * a state nobody asked for, and it would rejoin from a password that is no
     * longer stored the moment the toggle moved. */
    svc_net_wifi_disconnect();
    if (net_creds_forget(s_w_ssid_txt)) net_creds_save();
}

static void w_disc_cb(lv_event_t *e) { (void)e; svc_net_wifi_disconnect(); }

static void w_show(lv_obj_t *o, bool on)
{
    if (o == NULL) return;
    if (on) lv_obj_set_hidden(o, false);
    else    lv_obj_set_hidden(o, true);
}

static void w_set(lv_obj_t *l, const char *t)
{
    if (l == NULL) return;
    const char *cur = lv_label_get_text(l);
    if (cur && strcmp(cur, t) == 0) return;
    lv_label_set_text(l, t);
}

static void w_tick(lv_timer_t *t)
{
    (void)t;

    /* A SURVEY, BUT ONLY WHILE SOMEBODY IS LOOKING AT THE LIST. Joining a
     * network stops the promiscuous sweep that fills it -- one radio -- so
     * without this the list empties the moment you connect and never comes
     * back. Every eight seconds rather than every tick: a scan steps off the
     * working channel, and doing that once a second to a screen nobody is
     * reading is a connection made worse for nothing. */
    static uint32_t last_scan;
    const uint32_t now = lv_tick_get();
    if (last_scan == 0 || (uint32_t)(now - last_scan) > 8000) {
        last_scan = now;
        svc_net_wifi_scan();
    }

    net_status_t wifi, eth;
    memset(&wifi, 0, sizeof wifi);
    const bool have = svc_net_wifi_status(&wifi);
    const bool eth_up = svc_net_eth_status(&eth) && eth.connected;

    /* HIDDEN, NOT DESTROYED. Six rows of "—" is a card that looks broken, and
     * building them only when there is a connection would mean rebuilding the
     * card every time somebody walks out of range -- which is the thing this
     * screen exists not to do. lv_obj_set_hidden() keeps every pointer
     * valid and every timer pointing at something real. */
    w_show(lv_obj_get_parent(s_w_link),  have && wifi.connected);
    w_show(lv_obj_get_parent(s_w_state), have && wifi.connected);
    w_show(lv_obj_get_parent(s_w_ip),    have && wifi.connected);
    w_show(lv_obj_get_parent(s_w_mask),  have && wifi.connected);
    w_show(lv_obj_get_parent(s_w_gw),    have && wifi.connected);
    w_show(lv_obj_get_parent(s_w_dns),   have && wifi.connected);

    if (!have || !wifi.connected) {
        s_w_ssid_txt[0] = '\0';
        w_set(s_w_ssid, settings_d(D_NO_CONN));
        w_show(s_w_auto_row, false);
        w_show(s_w_forget, false);
        w_show(s_w_disc, false);
        return;
    }

    snprintf(s_w_ssid_txt, sizeof s_w_ssid_txt, "%s", wifi.ssid);
    w_set(s_w_ssid, wifi.ssid);

    /* The PHY mode and the signal, which is the pair that says whether this
     * connection is any good. No bit rate: there is none to read -- see
     * settings_phy_name(). */
    char buf[64];
    const char *phy = settings_phy_name(wifi.phy);
    if (phy[0] && wifi.channel)
        snprintf(buf, sizeof buf, "%s · %s %u · %d dBm", phy,
                 settings_d(D_CHANNEL), (unsigned)wifi.channel, (int)wifi.rssi);
    else if (phy[0])
        snprintf(buf, sizeof buf, "%s · %d dBm", phy, (int)wifi.rssi);
    else
        snprintf(buf, sizeof buf, "%d dBm", (int)wifi.rssi);
    w_set(s_w_link, buf);

    w_set(s_w_state, settings_d(eth_up ? D_STANDBY : D_IN_USE));
    w_set(s_w_ip,   wifi.ip[0]      ? wifi.ip      : "—");
    w_set(s_w_mask, wifi.netmask[0] ? wifi.netmask : "—");
    w_set(s_w_gw,   wifi.gw[0]      ? wifi.gw      : "—");
    w_set(s_w_dns,  wifi.dns[0]     ? wifi.dns     : "—");

    const bool known = net_creds_find(s_w_ssid_txt) != NULL;
    w_show(s_w_auto_row, known);
    w_show(s_w_forget, known);
    w_show(s_w_disc, true);
}

static int rd_w_auto(void) { return net_creds_auto(s_w_ssid_txt); }

static void w_gone(lv_event_t *e)
{
    (void)e;
    if (s_w_tick) { lv_timer_delete(s_w_tick); s_w_tick = NULL; }
    s_w_ssid = s_w_link = s_w_state = NULL;
    s_w_ip = s_w_mask = s_w_gw = s_w_dns = NULL;
    s_w_auto_row = s_w_forget = s_w_disc = NULL;
}

static lv_obj_t *w_button(lv_obj_t *parent, const char *text, uint32_t colour,
                          lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_width(b, LV_PCT(100));
    lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), LV_PART_MAIN);
    lv_obj_center(l);
    return b;
}

void settings_wifi_detail(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root);
    radio_switch(c, D_WIFI, OS_RADIO_WIFI, settings_rd_wifi);

    net_creds_load();

    settings_group_head(root, settings_d(D_CUR_NET));
    lv_obj_t *cc = settings_card(root);
    s_w_ssid  = settings_value_row(cc, settings_d(D_NET), "…");
    s_w_link  = settings_value_row(cc, settings_d(D_LINK), "…");
    s_w_state = settings_value_row(cc, settings_d(D_VDB_STATE), "…");
    s_w_ip    = settings_value_row(cc, settings_d(D_IPADDR),   "…");
    s_w_mask  = settings_value_row(cc, settings_d(D_NETMASK2), "…");
    s_w_gw    = settings_value_row(cc, settings_d(D_ROUTER),   "…");
    s_w_dns   = settings_value_row(cc, settings_d(D_DNS),      "…");

    s_w_auto_row = settings_row(cc, settings_d(D_AUTOJOIN_SHORT));
    lv_obj_t *sw = lv_switch_create(s_w_auto_row);
    lv_obj_add_event_cb(sw, w_auto_cb, LV_EVENT_VALUE_CHANGED, NULL);
    settings_mirror_add(sw, MIRROR_SWITCH, rd_w_auto);

    s_w_disc   = w_button(root, settings_d(D_WJ_DISCONNECT), 0xe6edf3, w_disc_cb);
    s_w_forget = w_button(root, settings_d(D_WJ_FORGET),     0xff9d9d, w_forget_cb);

    /* The networks around you, from the scanner, which has them whichever mode
     * the co-processor is in -- but not in the order it heard them. See
     * net_list() for what that order costs. */
    const scan_net_t *view[24];
    int known = 0;
    const int shown = net_list(view, (int)(sizeof view / sizeof view[0]), &known);

    if (known > 0) {
        settings_group_head(root, settings_d(D_KNOWN_NETS));
        lv_obj_t *kc = settings_card(root);
        for (int i = 0; i < known; i++) net_row(kc, view[i]);
    }
    if (shown > known) {
        settings_group_head(root, settings_d(D_OTHER_NETS));
        lv_obj_t *lc = settings_card(root);
        for (int i = known; i < shown; i++) net_row(lc, view[i]);
    }

    radio_note(root, settings_d(D_WIFI_NOTE));

    w_tick(NULL);
    s_w_tick = lv_timer_create(w_tick, 1000, NULL);
    lv_obj_add_event_cb(root, w_gone, LV_EVENT_DELETE, NULL);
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
EXT_RAM_BSS_ATTR static mesh_config_t s_mesh_cfg;
static lv_obj_t     *s_mesh_params;
static lv_obj_t     *s_mesh_prec;
static lv_obj_t     *s_mesh_long;
static lv_obj_t     *s_mesh_short;
static lv_obj_t     *s_mesh_name_note;
static lv_timer_t   *s_mesh_name_timer;
static lv_obj_t     *s_mesh_status;        /* the sentence, under the names */
static lv_obj_t     *s_mesh_status_count;  /* "41 / 80 bytes" */
static lv_obj_t     *s_mesh_status_when;   /* "Sent 3 min ago · again in 11 h" */
static lv_obj_t     *s_mesh_status_x;      /* clear, only while there is text */
static lv_timer_t   *s_mesh_status_timer;
static bool          s_mesh_status_fixing; /* our own set_text, not typing */

/* THE STATUS IS SENT WHEN IT IS DONE, NOT WHILE IT IS TYPED. The names save on
 * a half-second pause because saving costs nothing; a status that saved the
 * same way would go on the air at every pause, and every one of those is a
 * broadcast the whole mesh pays airtime for. So it is applied when the field
 * loses focus, on Enter, on the clear button and when the screen goes. */
static void mesh_status_apply(void)
{
    if (s_mesh_status == NULL) return;
    char old[MESH_STATUS_MAX];
    snprintf(old, sizeof old, "%s", s_mesh_cfg.status);
    mesh_config_set_status(&s_mesh_cfg, lv_textarea_get_text(s_mesh_status));
    if (strcmp(old, s_mesh_cfg.status) == 0) return;
    if (mesh_config_save(&s_mesh_cfg)) svc_mesh_set_status(s_mesh_cfg.status);
}

static void mesh_status_when_refresh(void)
{
    if (s_mesh_status_when == NULL) return;
    svc_mesh_status_info_t in;
    svc_mesh_status_info(&in);
    char a[16], b[16], t[96];
    if (s_mesh_cfg.status[0] == '\0' && !in.pending) {
        t[0] = '\0';
    } else if (!in.on_air) {
        snprintf(t, sizeof t, "%s", settings_d(D_MESH_STATUS_OFF));
    } else if (in.pending) {
        snprintf(t, sizeof t, "%s", settings_d(D_MESH_STATUS_SENDING));
    } else if (in.sent && in.next_s) {
        svc_mesh_fmt_span(a, sizeof a, in.ago_s);
        svc_mesh_fmt_span(b, sizeof b, in.next_s);
        snprintf(t, sizeof t, settings_d(D_MESH_STATUS_SENT), a, b);
    } else if (in.sent) {
        svc_mesh_fmt_span(a, sizeof a, in.ago_s);
        snprintf(t, sizeof t, settings_d(D_MESH_STATUS_SENT_ONLY), a);
    } else if (in.next_s) {
        svc_mesh_fmt_span(b, sizeof b, in.next_s);
        snprintf(t, sizeof t, settings_d(D_MESH_STATUS_FIRST), b);
    } else {
        t[0] = '\0';
    }
    lv_label_set_text(s_mesh_status_when, t);
    lv_obj_set_hidden(s_mesh_status_when, t[0] == '\0');
}

static void mesh_status_tick(lv_timer_t *t) { (void)t; mesh_status_when_refresh(); }

/* The budget is BYTES, the firmware's nanopb max_size, and the textarea only
 * counts characters -- an "ñ" is two and an emoji four. So the cut is made
 * here, on a character boundary, and the counter says bytes. */
static void mesh_status_changed(lv_event_t *e)
{
    (void)e;
    if (s_mesh_status == NULL || s_mesh_status_fixing) return;
    const char *t = lv_textarea_get_text(s_mesh_status);
    size_t n = strlen(t);
    if (n > MESH_STATUS_MAX - 1) {
        char cut[MESH_STATUS_MAX];
        n = MESH_STATUS_MAX - 1;
        while (n && ((unsigned char)t[n] & 0xC0u) == 0x80u) n--;
        memcpy(cut, t, n);
        cut[n] = '\0';
        s_mesh_status_fixing = true;
        lv_textarea_set_text(s_mesh_status, cut);
        s_mesh_status_fixing = false;
        os_haptic_tick();
    }
    char c[32];
    snprintf(c, sizeof c, settings_d(D_MESH_STATUS_BYTES), (unsigned)n);
    lv_label_set_text(s_mesh_status_count, c);
    lv_obj_set_hidden(s_mesh_status_x, n == 0);
}

static void mesh_status_done(lv_event_t *e)
{
    (void)e;
    mesh_status_apply();
    mesh_status_when_refresh();
}

static void mesh_status_clear_cb(lv_event_t *e)
{
    (void)e;
    if (s_mesh_status == NULL) return;
    lv_textarea_set_text(s_mesh_status, "");
    mesh_status_apply();
    mesh_status_when_refresh();
}

static void mesh_status_deleted(lv_event_t *e)
{
    (void)e;
    mesh_status_apply();               /* leaving the screen is being done */
    if (s_mesh_status_timer) lv_timer_delete(s_mesh_status_timer);
    s_mesh_status_timer = NULL;
    s_mesh_status = s_mesh_status_count = s_mesh_status_when = s_mesh_status_x = NULL;
}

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

    char old_long[MESH_LONG_NAME_MAX], old_short[MESH_SHORT_NAME_MAX];
    snprintf(old_long, sizeof old_long, "%s", s_mesh_cfg.long_name);
    snprintf(old_short, sizeof old_short, "%s", s_mesh_cfg.short_name);
    snprintf(s_mesh_cfg.long_name, sizeof s_mesh_cfg.long_name, "%s", ln ? ln : "");

    const size_t n = sn ? strlen(sn) : 0;
    if (n >= 2 || n == 0) {
        /* Truncation is the point -- a Meshtastic short name is four bytes --
         * so the cap is written down rather than left to snprintf's return
         * value, which nothing here reads. */
        snprintf(s_mesh_cfg.short_name, sizeof s_mesh_cfg.short_name, "%.*s",
                 (int)(sizeof s_mesh_cfg.short_name - 1), sn);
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
    if (strcmp(old_long, s_mesh_cfg.long_name) == 0 &&
        strcmp(old_short, s_mesh_cfg.short_name) == 0) return;
    if (mesh_config_save(&s_mesh_cfg)) {
        svc_mesh_reconfigure();
    }
}

static void mesh_name_debounced(lv_timer_t *t)
{
    lv_timer_delete(t);
    s_mesh_name_timer = NULL;
    mesh_name_cb(NULL);
}

static void mesh_name_changed(lv_event_t *e)
{
    (void)e;
    if (s_mesh_name_timer) lv_timer_delete(s_mesh_name_timer);
    s_mesh_name_timer = lv_timer_create(mesh_name_debounced, 500, NULL);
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
    if (mesh_config_save(&s_mesh_cfg)) svc_mesh_reconfigure();
}
static void mesh_dist_cb(lv_event_t *e)
{
    const uint32_t i = lv_dropdown_get_selected(lv_event_get_target(e));
    if (i >= (uint32_t)POS_DIST_COUNT) return;
    s_mesh_cfg.position_min_distance_m = POS_DIST_M[i];
    if (mesh_config_save(&s_mesh_cfg)) svc_mesh_reconfigure();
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
/* The airtime rows, refreshed once a second while the screen is open. */
static lv_obj_t   *s_air_value, *s_air_bar, *s_air_detail, *s_air_util, *s_air_note;
static lv_timer_t *s_air_timer;

static void mesh_detail_forget(void)
{
    s_mesh_params = s_mesh_prec = s_mesh_long = s_mesh_short = NULL;
    s_mesh_name_note = s_mesh_every = s_mesh_smart = s_mesh_dist = NULL;
    s_air_value = s_air_bar = s_air_detail = s_air_util = s_air_note = NULL;
}

static void mesh_detail_gone(lv_event_t *e)
{
    (void)e;
    if (s_mesh_name_timer) {
        lv_timer_delete(s_mesh_name_timer);
        s_mesh_name_timer = NULL;
        mesh_name_cb(NULL);
    }
    if (s_air_timer) {
        lv_timer_delete(s_air_timer);
        s_air_timer = NULL;
    }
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
    if (mesh_config_save(&s_mesh_cfg)) svc_mesh_reconfigure();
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
    if (mesh_config_save(&s_mesh_cfg)) svc_mesh_reconfigure();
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
    if (mesh_config_save(&s_mesh_cfg)) svc_mesh_reconfigure();
    mesh_pos_sync();
}

/* "62.5 kHz · SF7 · CR 4/5 · 869.618 MHz · slot 4" — what the chosen preset
 * resolves to. Written out because a preset name means nothing to somebody
 * comparing against another node's screen. */
static void mesh_params_text(char *out, size_t cap, const mesh_config_t *cfg)
{
    const mesh_preset_t *p = mesh_preset_by_name(cfg->preset);
    if (p == NULL) { snprintf(out, cap, "-"); return; }

    const uint32_t hz = mesh_config_frequency_hz(cfg);
    if (!hz) { snprintf(out, cap, "-"); return; }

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
    mesh_params_text(line, sizeof line, &s_mesh_cfg);
    lv_label_set_text(s_mesh_params, line);
}

static void mesh_preset_cb(lv_event_t *e)
{
    const uint32_t i = lv_dropdown_get_selected(lv_event_get_target(e));
    if (i >= mesh_preset_count) return;

    snprintf(s_mesh_cfg.preset, sizeof s_mesh_cfg.preset, "%s",
             mesh_presets[i].name);
    s_mesh_cfg.slot = mesh_presets[i].slot;
    s_mesh_cfg.override_freq_hz = 0;
    /* Not housekeeping: a channel with an empty name hashes the PRESET's name,
     * so changing the preset moves the default channel's hash. Leaving the old
     * one behind would match nothing and look like a dead radio. */
    mesh_config_reprepare(&s_mesh_cfg);
    /* And retune: a preset that is saved but not applied is a screen showing
     * one frequency while the antenna listens on another. */
    if (mesh_config_save(&s_mesh_cfg)) svc_mesh_reconfigure();
    mesh_params_refresh();
}

static void mesh_hops_cb(lv_event_t *e)
{
    s_mesh_cfg.hop_limit = (uint8_t)lv_dropdown_get_selected(lv_event_get_target(e));
    /* svc_mesh caches the hop limit when the radio is tuned. */
    if (mesh_config_save(&s_mesh_cfg)) svc_mesh_reconfigure();
}

static void mesh_alert_cb(lv_event_t *e)
{
    const unsigned slot = (unsigned)(uintptr_t)lv_event_get_user_data(e);
    mesh_conv_t conv = {.dm = slot == MESH_CHANNEL_SLOTS,
                        .channel = (uint8_t)slot};
    svc_mesh_alert_set_muted(&conv,
        !lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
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

static void chan_list_create(lv_obj_t *root);
static lv_obj_t *s_chan_list_root;
static int s_chan_slot;
static lv_obj_t *s_chan_remove_error;

static lv_obj_t *chan_plain(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_clickable(o, false);
    lv_obj_set_scrollable(o, false);
    return o;
}

static lv_obj_t *chan_text(lv_obj_t *parent, const char *text, bool title)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, title ? &aether_font_32 : &aether_font_20, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(title ? 0xe6edf3 : 0x9da7b3), 0);
    return l;
}

static lv_obj_t *chan_button(lv_obj_t *parent, const char *text, bool primary,
                             lv_event_cb_t cb, void *data)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(primary ? 0x1f6feb : 0x21262d), 0);
    lv_obj_set_style_radius(b, 16, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, data);
    lv_obj_t *l = lv_label_create(b);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(l, &aether_font_26, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_label_set_text(l, text);
    lv_obj_center(l);
    return b;
}

static void chan_page_layout(lv_event_t *e)
{
    lv_obj_t *root = lv_event_get_target(e), *body = lv_event_get_user_data(e);
    lv_obj_t *info = lv_obj_get_child(body, 0), *actions = lv_obj_get_child(body, 1);
    const bool wide = lv_obj_get_width(root) > lv_obj_get_height(root);
    lv_obj_set_style_pad_ver(root, wide ? 16 : 32, 0);
    lv_obj_set_flex_flow(body, wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(info, wide ? 0 : LV_PCT(100));
    lv_obj_set_height(info, wide ? LV_PCT(100) : 0);
    lv_obj_set_flex_grow(info, 1);
    lv_obj_set_width(actions, wide ? 320 : LV_PCT(100));
    lv_obj_set_height(actions, LV_SIZE_CONTENT);
}

static void chan_columns(lv_obj_t *root, const char *title,
                          lv_obj_t **info, lv_obj_t **actions)
{
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(root, 32, 0);
    lv_obj_set_style_pad_ver(root, 32, 0);
    lv_obj_set_style_pad_row(root, 16, 0);
    lv_obj_set_scrollable(root, false);
    chan_text(root, title, true);
    lv_obj_t *body = chan_plain(root);
    lv_obj_set_size(body, LV_PCT(100), 0);
    lv_obj_set_flex_grow(body, 1);
    lv_obj_set_style_pad_row(body, 24, 0);
    lv_obj_set_style_pad_column(body, 32, 0);
    *info = chan_plain(body);
    lv_obj_set_flex_flow(*info, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(*info, 16, 0);
    lv_obj_set_scrollable(*info, true);
    lv_obj_set_scroll_dir(*info, LV_DIR_VER);
    os_corner_list_end(*info, 16);
    *actions = chan_plain(body);
    lv_obj_set_flex_flow(*actions, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(*actions, 16, 0);
    lv_obj_add_event_cb(root, chan_page_layout, LV_EVENT_SIZE_CHANGED, body);
    lv_obj_update_layout(root);
    lv_obj_send_event(root, LV_EVENT_SIZE_CHANGED, NULL);
}

static void chan_list_refresh(void)
{
    mesh_config_load(&s_mesh_cfg);
    if (s_chan_list_root) {
        lv_obj_remove_event_cb(s_chan_list_root, chan_page_layout);
        lv_obj_clean(s_chan_list_root);
        chan_list_create(s_chan_list_root);
    }
    os_input_hide();
}

static void chan_cancel_cb(lv_event_t *e) { (void)e; os_view_pop(); }

static void chan_remove_do(lv_event_t *e)
{
    (void)e;
    if (s_chan_slot <= 0 || s_chan_slot >= MESH_CHANNEL_SLOTS) return;
    if (!svc_mesh_channel_remove((uint8_t)s_chan_slot)) {
        if (s_chan_remove_error)
            lv_label_set_text(s_chan_remove_error, settings_d(D_MESH_CHAN_SAVE_ERROR));
        return;
    }
    os_view_pop();                /* confirmation */
    os_view_pop();                /* channel detail/editor */
    chan_list_refresh();
}

static void chan_remove_destroy(void) { s_chan_remove_error = NULL; }
static void chan_remove_create(lv_obj_t *root)
{
    lv_obj_t *info, *actions;
    chan_columns(root, settings_d(D_MESH_CHAN_REMOVE_TITLE), &info, &actions);
    const mesh_channel_t *ch = &s_mesh_cfg.channels[s_chan_slot];
    chan_text(info, mesh_channel_effective_name(ch), true);
    lv_obj_t *note = chan_text(info, settings_d(D_MESH_CHAN_REMOVE_NOTE), false);
    lv_obj_set_style_text_font(note, &aether_font_26, 0);
    chan_button(actions, settings_d(D_MESH_CHAN_CANCEL), false, chan_cancel_cb, NULL);
    char label[128];
    snprintf(label, sizeof label, settings_d(D_MESH_CHAN_REMOVE_NAMED), mesh_channel_effective_name(ch));
    lv_obj_t *b = chan_button(actions, label, false, chan_remove_do, NULL);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x5a1e1e), 0);
    lv_obj_set_style_text_color(b, lv_color_hex(0xffb4b4), 0);
    lv_label_set_long_mode(lv_obj_get_child(b, 0), LV_LABEL_LONG_MODE_DOTS);
    s_chan_remove_error = chan_text(actions, "", false);
    lv_obj_set_style_text_color(s_chan_remove_error, lv_color_hex(0xff7b72), 0);
}

static void chan_forget_cb(lv_event_t *e)
{
    (void)e;
    if (s_chan_slot <= 0 || s_chan_slot >= MESH_CHANNEL_SLOTS ||
        !s_mesh_cfg.channels[s_chan_slot].enabled) return;
    const os_view_t v = {.on_create = chan_remove_create, .on_destroy = chan_remove_destroy};
    os_view_push(&v);
}

static void chan_detail_create(lv_obj_t *root)
{
    if (s_chan_slot < 0 || s_chan_slot >= MESH_CHANNEL_SLOTS) return;
    const mesh_channel_t *ch = &s_mesh_cfg.channels[s_chan_slot];
    const chan_kind_t kind = chan_kind(ch);
    lv_obj_t *info, *actions;
    chan_columns(root, mesh_channel_effective_name(ch), &info, &actions);
    chan_text(info, settings_d(s_chan_slot ? D_MESH_CHAN_SECONDARY : D_MESH_CHAN_PRIMARY), false);
    lv_obj_t *key = chan_text(info, chan_kind_text(kind), false);
    lv_obj_set_style_text_font(key, &aether_font_26, 0);
    lv_obj_set_style_text_color(key, lv_color_hex(chan_kind_colour(kind)), 0);
    if (kind == CHAN_PUBLIC) chan_text(info, settings_d(D_MESH_CHAN_PUBLIC_NOTE), false);
    if (kind == CHAN_CLEAR) chan_text(info, settings_d(D_MESH_CHAN_CLEAR_NOTE), false);
    char value[16];
    snprintf(value, sizeof value, "%d", s_chan_slot);
    settings_info_row(info, settings_d(D_MESH_CHAN_SLOT), value);
    snprintf(value, sizeof value, "0x%02X", ch->hash);
    settings_info_row(info, settings_d(D_MESH_CHAN_HASH), value);
    if (s_chan_slot && kind != CHAN_EMPTY)
        chan_button(actions, settings_d(D_MESH_CHAN_REMOVE), false, chan_forget_cb, NULL);
    else chan_text(actions, settings_d(D_MESH_CHAN_PRIMARY_NOTE), false);
}

static void chan_open_cb(lv_event_t *e)
{
    s_chan_slot = (int)(intptr_t)lv_event_get_user_data(e);
    if (s_chan_slot < 0 || s_chan_slot >= MESH_CHANNEL_SLOTS) return;
    if (chan_kind(&s_mesh_cfg.channels[s_chan_slot]) == CHAN_EMPTY) return;

    static char title[48];
    snprintf(title, sizeof title, "%s",
             mesh_channel_effective_name(&s_mesh_cfg.channels[s_chan_slot]));
    const os_view_t v = {.on_create = chan_detail_create};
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
/* The list this editor was opened from. os_view_pop() reveals it as it was
 * left rather than rebuilding it, so a channel saved here would not appear in
 * the list behind until the whole screen was left and re-entered -- reported
 * exactly that way. */
static int        s_ce_slot;
static lv_obj_t  *s_ce_name;
static lv_obj_t  *s_ce_error;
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
    if (s_ce_slot <= 0 || s_ce_slot >= MESH_CHANNEL_SLOTS || !s_ce_name) return;
    const char *name = lv_textarea_get_text(s_ce_name);
    mesh_config_t next;
    mesh_config_load(&next);
    bool valid = name && name[0] && strlen(name) < sizeof next.channels[0].name;
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++)
        if (i != s_ce_slot && next.channels[i].enabled && !strcmp(next.channels[i].name, name)) valid = false;
    if (!valid) {
        lv_label_set_text(s_ce_error, settings_d(D_MESH_CHAN_NAME_ERROR));
        return;
    }
    mesh_channel_t *ch = &next.channels[s_ce_slot];
    snprintf(ch->name, sizeof ch->name, "%s", name);
    switch (s_ce_kind) {
    case CHAN_PUBLIC: ch->psk[0] = 1; ch->psk_len = 1; break;
    case CHAN_CLEAR: ch->psk_len = 0; break;
    default:
        if (ch->psk_len != 32) {
            for (size_t i = 0; i < 32; i += 4) {
                const uint32_t random = esp_random();
                memcpy(ch->psk + i, &random, sizeof random);
            }
            ch->psk_len = 32;
        }
        break;
    }
    ch->enabled = true;
    mesh_config_reprepare(&next);
    if (!mesh_config_save(&next)) {
        lv_label_set_text(s_ce_error, settings_d(D_MESH_CHAN_SAVE_ERROR));
        return;
    }
    os_input_hide();
    svc_mesh_reconfigure();
    os_view_pop();
    chan_list_refresh();
    os_input_hide();
}

static void ce_delete_cb(lv_event_t *e)
{
    (void)e;
    s_chan_slot = s_ce_slot;
    chan_forget_cb(NULL);
}

static lv_obj_t *ce_chip(lv_obj_t *bar, const char *text, chan_kind_t k)
{
    lv_obj_t *b = lv_button_create(bar);
    lv_obj_set_width(b, 0);
    lv_obj_set_flex_grow(b, 1);
    lv_obj_set_height(b, OS_ROW_MIN);
    lv_obj_set_style_pad_all(b, 12, 0);
    lv_obj_set_style_radius(b, 16, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_add_event_cb(b, ce_kind_cb, LV_EVENT_CLICKED, (void *)(intptr_t)k);
    lv_obj_t *l = lv_label_create(b);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, &aether_font_20, 0);
    lv_obj_center(l);
    return b;
}

static void ce_deleted(lv_event_t *e)
{
    (void)e;
    os_input_hide();
    s_ce_name = s_ce_error = NULL;
    memset(s_ce_chips, 0, sizeof s_ce_chips);
}

static void chan_edit_create(lv_obj_t *root)
{
    lv_obj_add_event_cb(root, ce_deleted, LV_EVENT_DELETE, NULL);
    lv_obj_t *c = settings_detail_root(root);
    chan_text(c, settings_d(D_MESH_CHAN_CREATE), true);
    const mesh_channel_t *ch = &s_mesh_cfg.channels[s_ce_slot];

    char slot[24];
    snprintf(slot, sizeof slot, "%d", s_ce_slot);
    settings_info_row(c, settings_d(D_MESH_CHAN_SLOT), slot);

    lv_obj_t *nr = settings_stacked(c, settings_d(D_MESH_CHAN_NAME));
    s_ce_name = lv_textarea_create(nr);
    lv_obj_set_width(s_ce_name, LV_PCT(100));
    lv_obj_set_style_text_font(s_ce_name, &aether_font_26, 0);
    lv_textarea_set_one_line(s_ce_name, true);
    lv_textarea_set_max_length(s_ce_name, MESH_CHANNEL_NAME_MAX - 1);
    lv_textarea_set_text(s_ce_name, ch->name);
    os_input_bind(s_ce_name);
    os_input_set_autocap(s_ce_name, true);

    lv_obj_t *kb = lv_obj_create(c);
    lv_obj_set_size(kb, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(kb, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(kb, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(kb, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(kb, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_column(kb, OS_CHIP_GAP, LV_PART_MAIN);
    lv_obj_set_flex_flow(kb, LV_FLEX_FLOW_ROW);
    lv_obj_set_scrollable(kb, false);
    s_ce_chips[0] = ce_chip(kb, settings_d(D_MESH_CHAN_PUBLIC),  CHAN_PUBLIC);
    s_ce_chips[1] = ce_chip(kb, settings_d(D_MESH_CHAN_PRIVATE), CHAN_PRIVATE);
    s_ce_chips[2] = ce_chip(kb, settings_d(D_MESH_CHAN_CLEAR),   CHAN_CLEAR);
    ce_paint();

    settings_hint(c, settings_d(D_MESH_CHAN_NEW_NOTE));
    s_ce_error = chan_text(c, "", false);
    lv_obj_set_style_text_color(s_ce_error, lv_color_hex(0xff7b72), 0);

    lv_obj_t *sv = lv_button_create(c);
    lv_obj_set_width(sv, LV_PCT(100));
    lv_obj_set_height(sv, OS_ROW_MIN);
    lv_obj_set_style_bg_color(sv, lv_color_hex(0x1f6feb), LV_PART_MAIN);
    lv_obj_set_style_radius(sv, 10, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(sv, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(sv, ce_save_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_center(lv_label_create(sv));
    lv_label_set_text(lv_obj_get_child(sv, 0), settings_d(D_MESH_CHAN_SAVE));
    lv_obj_set_style_text_font(lv_obj_get_child(sv, 0), &aether_font_26, 0);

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

static lv_obj_t *s_chan_join_field, *s_chan_join_error;
static void chan_join_destroy(void)
{
    os_input_hide();
    s_chan_join_field = s_chan_join_error = NULL;
}
static void chan_join_done(void)
{
    os_view_pop();                /* link entry, after the preview has closed */
    chan_list_refresh();
    os_input_hide();
}
static void chan_join_preview_cb(lv_event_t *e)
{
    (void)e;
    if (!s_chan_join_field) return;
    const char *text = lv_textarea_get_text(s_chan_join_field);
    mesh_url_t parsed;
    if (!mesh_url_decode(text, &parsed) || !parsed.channel_count) {
        lv_label_set_text(s_chan_join_error, settings_d(D_MESH_CHAN_INVALID));
        return;
    }
    os_input_hide();
    os_codeinfo_show_mesh(text, chan_join_done);
}
static void chan_paste_cb(lv_event_t *e)
{
    (void)e;
    if (s_chan_join_field) {
        lv_textarea_set_text(s_chan_join_field, os_clipboard_get());
        lv_label_set_text(s_chan_join_error, "");
    }
}
static void chan_link_cb(lv_event_t *e)
{
    (void)e;
    if (s_chan_join_field) {
        os_input_focus(s_chan_join_field);
    }
}
static void chan_scan_cb(lv_event_t *e)
{
    (void)e;
    os_input_hide();
    os_app_open("camera");
}
static void chan_join_create(lv_obj_t *root)
{
    lv_obj_t *methods, *form;
    chan_columns(root, settings_d(D_MESH_CHAN_JOIN), &methods, &form);
    chan_button(methods, settings_d(D_MESH_CHAN_SCAN), false, chan_scan_cb, NULL);
    chan_button(methods, settings_d(D_MESH_CHAN_LINK), false, chan_link_cb, NULL);
    chan_text(methods, settings_d(D_MESH_CHAN_LINK_NOTE), false);
    chan_text(form, settings_d(D_MESH_CHAN_LINK), false);
    s_chan_join_field = lv_textarea_create(form);
    lv_obj_set_size(s_chan_join_field, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_text_font(s_chan_join_field, &aether_font_26, 0);
    lv_textarea_set_one_line(s_chan_join_field, true);
    lv_obj_set_height(s_chan_join_field, OS_ROW_MIN);
    lv_textarea_set_max_length(s_chan_join_field, MESH_URL_MAX - 1);
    lv_textarea_set_placeholder_text(s_chan_join_field, "https://meshtastic.org/e/#...");
    os_input_bind(s_chan_join_field);
    chan_button(form, settings_d(D_MESH_CHAN_PASTE), false, chan_paste_cb, NULL);
    chan_button(form, settings_d(D_MESH_CHAN_PREVIEW), true, chan_join_preview_cb, NULL);
    s_chan_join_error = chan_text(methods, "", false);
    lv_obj_set_style_text_color(s_chan_join_error, lv_color_hex(0xff7b72), 0);
}
static void chan_join_open(lv_event_t *e)
{
    (void)e;
    const os_view_t v = {.on_create = chan_join_create, .on_destroy = chan_join_destroy};
    os_view_push(&v);
}
static void chan_create_open(lv_event_t *e)
{
    (void)e;
    for (int i = 1; i < MESH_CHANNEL_SLOTS; i++) {
        if (!s_mesh_cfg.channels[i].enabled) {
            s_ce_slot = i;
            s_ce_kind = CHAN_PUBLIC;
            const os_view_t v = {.on_create = chan_edit_create};
            os_view_push(&v);
            return;
        }
    }
}

static void chan_list_deleted(lv_event_t *e)
{
    if (lv_event_get_target(e) == s_chan_list_root) s_chan_list_root = NULL;
}
static void chan_list_create(lv_obj_t *root)
{
    s_chan_list_root = root;
    lv_obj_remove_event_cb(root, chan_list_deleted);
    lv_obj_add_event_cb(root, chan_list_deleted, LV_EVENT_DELETE, NULL);
    lv_obj_t *list, *actions;
    chan_columns(root, settings_d(D_MESH_CHANS), &list, &actions);
    unsigned count = 0;
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        const mesh_channel_t *ch = &s_mesh_cfg.channels[i];
        if (!ch->enabled) continue;
        count++;
        lv_obj_t *card = lv_button_create(list);
        lv_obj_set_size(card, LV_PCT(100), OS_TOUCH_COMFY);
        lv_obj_set_style_bg_color(card, lv_color_hex(0x161b22), 0);
        lv_obj_set_style_shadow_width(card, 0, 0);
        lv_obj_set_style_radius(card, 16, 0);
        lv_obj_set_style_pad_hor(card, 24, 0);
        lv_obj_set_style_pad_ver(card, 16, 0);
        lv_obj_set_style_pad_row(card, 8, 0);
        lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
        lv_obj_add_event_cb(card, chan_open_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *name = chan_text(card, mesh_channel_effective_name(ch), false);
        lv_obj_set_style_text_font(name, &aether_font_26, 0);
        lv_obj_set_style_text_color(name, lv_color_hex(0xe6edf3), 0);
        lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
        char meta[128];
        snprintf(meta, sizeof meta, "%s · %s", settings_d(i ? D_MESH_CHAN_SECONDARY : D_MESH_CHAN_PRIMARY),
                 chan_kind_text(chan_kind(ch)));
        chan_text(card, meta, false);
    }
    char caption[96];
    snprintf(caption, sizeof caption, settings_d(D_MESH_CHAN_COUNT), count, (unsigned)MESH_CHANNEL_SLOTS);
    lv_obj_t *total = chan_text(root, caption, false);
    lv_obj_move_to_index(total, 1);
    lv_obj_t *join = chan_button(actions, settings_d(D_MESH_CHAN_JOIN), true, chan_join_open, NULL);
    lv_obj_t *create = chan_button(actions, settings_d(D_MESH_CHAN_CREATE), false, chan_create_open, NULL);
    if (count == MESH_CHANNEL_SLOTS) {
        /* Joining may update an existing channel, so keep its entry available. */
        lv_obj_add_state(create, LV_STATE_DISABLED);
        chan_text(actions, settings_d(D_MESH_CHAN_FULL), false);
    }
    (void)join;
    lv_obj_update_layout(root);
    lv_obj_send_event(root, LV_EVENT_SIZE_CHANGED, NULL);
}

static void chan_list_open(lv_event_t *e)
{
    (void)e;
    mesh_config_load(&s_mesh_cfg);
    const os_view_t v = {.on_create = chan_list_create};
    os_view_push(&v);
}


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
/* THE DUTY-CYCLE BUDGET, SHOWN.
 *
 * 869.4-869.65 MHz allows 10 % -- 360 s of transmission per rolling hour --
 * and mesh_phy_board refuses a packet that would go over. Refused sends were
 * the only sign of it; this is the number behind them. Green while there is
 * room, amber from 80 %, red once spent. Mockup: docs/mockups/meshtastic-airtime.svg. */
static void mesh_air_tick(lv_timer_t *t)
{
    (void)t;
    if (s_air_value == NULL) return;
    svc_mesh_stats_t st;
    svc_mesh_stats(&st);
    const uint32_t limit = st.airtime_limit_ms ? st.airtime_limit_ms : 360000u;
    const uint32_t spent = st.airtime_ms > limit ? limit : st.airtime_ms;
    const uint32_t pct = (uint32_t)(((uint64_t)spent * 100u) / limit);
    const uint32_t colour = pct >= 100 ? 0xe5484d : pct >= 80 ? 0xf0b429 : 0x2f9e44;

    char buf[160];
    /* Whole seconds, rounded up: a first short packet reads "1 s", never
     * "0 s" beside a bar that has started to fill. */
    snprintf(buf, sizeof buf, "%u s", (unsigned)((st.airtime_ms + 999u) / 1000u));
    lv_label_set_text(s_air_value, buf);
    lv_obj_set_style_text_color(s_air_value,
        lv_color_hex(pct >= 80 ? colour : 0xe6edf3), LV_PART_MAIN);

    lv_bar_set_value(s_air_bar, (int32_t)pct, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_air_bar, lv_color_hex(colour), LV_PART_INDICATOR);

    snprintf(buf, sizeof buf, "%u %% %s", (unsigned)pct, settings_d(D_MESH_AIRTIME_OF));
    lv_label_set_text(s_air_detail, buf);

    snprintf(buf, sizeof buf, "%u %% " LV_SYMBOL_BULLET " %s",
             (unsigned)(st.channel_util_pct + 0.5f), settings_d(D_MESH_LAST_MIN));
    lv_label_set_text(s_air_util, buf);

    lv_label_set_text(s_air_note, settings_d(pct >= 100 ? D_MESH_AIRTIME_SPENT
                                           : pct >= 80  ? D_MESH_AIRTIME_HIGH
                                                        : D_MESH_AIRTIME_NOTE));
    lv_obj_set_style_text_color(s_air_note,
        lv_color_hex(pct >= 80 ? colour : 0x7d8590), LV_PART_MAIN);
}

#if SETTINGS_HAS_ANTENNA_SELECTOR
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

static void ant_gone(lv_event_t *e)
{
    (void)e;
    s_ant_int = s_ant_ext = NULL;
}
#endif

void settings_mesh_detail(lv_obj_t *root)
{
    mesh_detail_forget();
    lv_obj_add_event_cb(root, mesh_detail_gone, LV_EVENT_DELETE, NULL);

    lv_obj_t *c = settings_detail_root(root);
    radio_switch(c, D_MESH_BG, OS_RADIO_MESH, settings_rd_mesh);
    settings_hint(c, settings_d(D_MESH_NOTE));

    /* THE LIVE RADIO READOUT IS GONE.
     *
     * Six rows repainting once a second were the instrument that proved M2
     * could hear a real mesh, and they earned their place while that was the
     * open question. It is not open any more: the node list fills, messages
     * arrive, and the numbers had become a debug panel on a settings screen
     * that everybody else has to scroll past. svc_mesh_stats() is still there
     * for the next investigation. */

#if SETTINGS_HAS_ANTENNA_SELECTOR
#ifdef AETHER_SIM
    if (board_info()->target == BOARD_TARGET_T_DISPLAY_P4)
#endif
    {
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
        lv_obj_set_scrollable(ab, false);
        s_ant_int = ant_chip(ab, settings_d(D_MESH_ANT_INT), BOARD_ANT_INTERNAL);
        s_ant_ext = ant_chip(ab, settings_d(D_MESH_ANT_EXT), BOARD_ANT_EXTERNAL);
        lv_obj_add_event_cb(s_ant_int, ant_gone, LV_EVENT_DELETE, NULL);
        ant_paint();
        settings_hint(c, settings_d(D_MESH_ANT_NOTE));
    }
#endif


    settings_group_head(root, settings_d(D_MESH_IDENTITY));
    c = settings_card(root);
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
    lv_obj_t *lr = settings_stacked(c, settings_d(D_MESH_LONG));
    s_mesh_long = lv_textarea_create(lr);
    lv_obj_set_width(s_mesh_long, LV_PCT(100));
    lv_textarea_set_one_line(s_mesh_long, true);
    lv_textarea_set_max_length(s_mesh_long, MESH_LONG_NAME_MAX - 1);
    lv_textarea_set_text(s_mesh_long, s_mesh_cfg.long_name);
    os_input_bind(s_mesh_long);
    os_input_set_autocap(s_mesh_long, true);

    lv_obj_t *sr = settings_row(c, settings_d(D_MESH_SHORT));
    s_mesh_short = lv_textarea_create(sr);
    lv_obj_set_width(s_mesh_short, 90);
    lv_textarea_set_one_line(s_mesh_short, true);
    lv_textarea_set_max_length(s_mesh_short, MESH_SHORT_NAME_MAX - 1);
    lv_textarea_set_text(s_mesh_short, s_mesh_cfg.short_name);
    os_input_bind(s_mesh_short);
    os_input_set_autocap(s_mesh_short, true);

    /* Saved when the field loses focus rather than behind a button: every other
     * control on this screen writes through, and one that needed a separate
     * Save would be the only place a change could be silently lost. */
    lv_obj_add_event_cb(s_mesh_long, mesh_name_cb, LV_EVENT_DEFOCUSED, NULL);
    lv_obj_add_event_cb(s_mesh_short, mesh_name_cb, LV_EVENT_DEFOCUSED, NULL);
    lv_obj_add_event_cb(s_mesh_long, mesh_name_changed, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s_mesh_short, mesh_name_changed, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s_mesh_long, mesh_name_cb, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(s_mesh_short, mesh_name_cb, LV_EVENT_READY, NULL);

    /* The status, under the names it travels with: the label with its byte
     * budget on one line, the field with its clear button, and when it last
     * went out. */
    lv_obj_t *st = settings_stacked(c, settings_d(D_MESH_STATUS));
    lv_obj_t *st_label = lv_obj_get_child(st, 0);
    lv_obj_t *st_head = lv_obj_create(st);
    lv_obj_remove_style_all(st_head);
    lv_obj_set_size(st_head, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(st_head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(st_head, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_move_to_index(st_head, 0);
    lv_obj_set_parent(st_label, st_head);
    s_mesh_status_count = lv_label_create(st_head);
    lv_obj_set_style_text_font(s_mesh_status_count, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_mesh_status_count, lv_color_hex(0x7d8590), LV_PART_MAIN);

    lv_obj_t *st_row = lv_obj_create(st);
    lv_obj_remove_style_all(st_row);
    lv_obj_set_size(st_row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(st_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(st_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(st_row, 8, LV_PART_MAIN);
    s_mesh_status = lv_textarea_create(st_row);
    lv_obj_set_width(s_mesh_status, 0);
    lv_obj_set_flex_grow(s_mesh_status, 1);
    lv_textarea_set_one_line(s_mesh_status, true);
    lv_textarea_set_text(s_mesh_status, s_mesh_cfg.status);
    os_input_bind(s_mesh_status);
    os_input_set_autocap(s_mesh_status, true);
    s_mesh_status_x = lv_button_create(st_row);
    /* 72 drawn beside a 52 px field, 96 under a thumb (§2's 48 dp). */
    lv_obj_set_size(s_mesh_status_x, 72, 72);
    lv_obj_set_ext_click_area(s_mesh_status_x, 12);
    lv_obj_set_style_radius(s_mesh_status_x, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_mesh_status_x, lv_color_hex(0x21262d), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(s_mesh_status_x, 0, LV_PART_MAIN);
    lv_obj_t *xl = lv_label_create(s_mesh_status_x);
    lv_label_set_text(xl, AETHER_SYM_CLOSE);
    lv_obj_set_style_text_font(xl, &aether_icons_20, LV_PART_MAIN);
    lv_obj_center(xl);
    lv_obj_add_event_cb(s_mesh_status_x, mesh_status_clear_cb, LV_EVENT_CLICKED, NULL);

    s_mesh_status_when = lv_label_create(st);
    lv_obj_set_style_text_font(s_mesh_status_when, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_mesh_status_when, lv_color_hex(0x7d8590), LV_PART_MAIN);

    lv_obj_add_event_cb(s_mesh_status, mesh_status_changed, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s_mesh_status, mesh_status_done, LV_EVENT_DEFOCUSED, NULL);
    lv_obj_add_event_cb(s_mesh_status, mesh_status_done, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(s_mesh_status, mesh_status_deleted, LV_EVENT_DELETE, NULL);
    mesh_status_changed(NULL);
    mesh_status_when_refresh();
    s_mesh_status_timer = lv_timer_create(mesh_status_tick, 2000, NULL);

    s_mesh_name_note = lv_label_create(c);
    lv_label_set_long_mode(s_mesh_name_note, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_mesh_name_note, LV_PCT(100));
    lv_label_set_text(s_mesh_name_note, settings_d(D_MESH_NAME_NOTE));
    lv_obj_set_style_text_color(s_mesh_name_note, lv_color_hex(0x7d8590), LV_PART_MAIN);

    /* Region is a label, not a control: the preset table, its slot arithmetic
     * and the 250 kHz span it is checked against are all EU868. Offering a
     * dropdown with one entry would imply the others were coming. */
    settings_group_head(root, settings_d(D_MESH_RADIO));
    c = settings_card(root);
    settings_info_row(c, settings_d(D_MESH_REGION), "EU 868");

    lv_obj_t *pr = settings_row(c, settings_d(D_MESH_PRESET));
    lv_obj_t *dd = settings_dropdown(pr, 130);
    char opts[192];
    size_t o = 0;
    for (size_t i = 0; i < mesh_preset_count && o < sizeof opts; i++) {
        o += (size_t)snprintf(opts + o, sizeof opts - o, "%s%s",
                              i ? "\n" : "", mesh_presets[i].name);
    }
    settings_dropdown_options(dd, opts);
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
    lv_label_set_long_mode(s_mesh_params, LV_LABEL_LONG_MODE_WRAP);
    mesh_params_refresh();

    lv_obj_t *hr = settings_row(c, settings_d(D_MESH_HOPS));
    lv_obj_t *hd = settings_dropdown(hr, 90);
    settings_dropdown_options(hd, "0\n1\n2\n3\n4\n5\n6\n7");
    lv_dropdown_set_selected(hd, s_mesh_cfg.hop_limit);
    lv_obj_add_event_cb(hd, mesh_hops_cb, LV_EVENT_VALUE_CHANGED, NULL);

    /* No power control. The service always transmits at the fitted PA's
     * ceiling (22 dBm on both chips), which in EU868's 869.4-869.65 MHz
     * sub-band is still below the 27 dBm it allows. A slider here used to be
     * saved and never applied; the row says what is actually emitted. */
    {
        char pw[64];
        snprintf(pw, sizeof pw, "%d dBm " LV_SYMBOL_BULLET " %s",
                 mesh_phy()->max_power_dbm(), settings_d(D_MESH_POWER_MAX));
        settings_info_row(c, settings_d(D_MESH_POWER), pw);
    }

    /* Airtime: value, bar, what the percentage is of, channel use, and a note
     * that turns amber and then red as the budget runs out. */
    s_air_value = settings_value_row(c, settings_d(D_MESH_AIRTIME), "");
    s_air_bar = lv_bar_create(c);
    lv_obj_set_width(s_air_bar, LV_PCT(100));
    lv_obj_set_height(s_air_bar, 8);
    /* The track has to show, or an empty hour draws nothing at all and a
     * nearly full one has no end to be measured against. */
    lv_obj_set_style_bg_color(s_air_bar, lv_color_hex(0x30363d), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_air_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_air_bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(s_air_bar, 4, LV_PART_MAIN);
    lv_obj_set_style_radius(s_air_bar, 4, LV_PART_INDICATOR);
    lv_bar_set_range(s_air_bar, 0, 100);
    s_air_detail = lv_label_create(c);
    lv_label_set_long_mode(s_air_detail, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_air_detail, LV_PCT(100));
    lv_obj_set_style_text_font(s_air_detail, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_air_detail, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_set_style_pad_top(s_air_detail, 8, LV_PART_MAIN);
    s_air_util = settings_value_row(c, settings_d(D_MESH_CHAN_USE), "");
    s_air_note = lv_label_create(c);
    lv_label_set_long_mode(s_air_note, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_air_note, LV_PCT(100));
    lv_obj_set_style_text_font(s_air_note, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(s_air_note, 10, LV_PART_MAIN);
    mesh_air_tick(NULL);
    if (s_air_timer) lv_timer_delete(s_air_timer);
    s_air_timer = lv_timer_create(mesh_air_tick, 1000, NULL);

    settings_group_head(root, settings_d(D_MESH_ALERTS));
    c = settings_card(root);
    for (unsigned slot = 0; slot <= MESH_CHANNEL_SLOTS; slot++) {
        if (slot < MESH_CHANNEL_SLOTS && !s_mesh_cfg.channels[slot].enabled) continue;
        mesh_conv_t conv = {.dm = slot == MESH_CHANNEL_SLOTS,
                            .channel = (uint8_t)slot};
        char label[64];
        if (conv.dm) snprintf(label, sizeof label, "%s", settings_d(D_MESH_ALERT_DIRECT));
        else snprintf(label, sizeof label, "#%s",
                      mesh_channel_effective_name(&s_mesh_cfg.channels[slot]));
        lv_obj_t *row = settings_row(c, label);
        lv_obj_t *sw = lv_switch_create(row);
        if (!svc_mesh_alert_muted(&conv)) lv_obj_add_state(sw, LV_STATE_CHECKED);
        lv_obj_add_event_cb(sw, mesh_alert_cb, LV_EVENT_VALUE_CHANGED,
                            (void *)(uintptr_t)slot);
    }

    /* Position, last and off. §6 of the analysis: a choice with a stated
     * consequence, never a side effect of anything else. */
    settings_group_head(root, settings_d(D_MESH_LOCATION));
    c = settings_card(root);
    lv_obj_t *pw = settings_row(c, settings_d(D_MESH_POS));
    lv_obj_t *psw = lv_switch_create(pw);
    if (s_mesh_cfg.position_enabled) lv_obj_add_state(psw, LV_STATE_CHECKED);

    lv_obj_t *pp = settings_row(c, settings_d(D_MESH_POS_PREC));
    s_mesh_prec = settings_dropdown(pp, 150);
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
    settings_dropdown_options(s_mesh_prec, popts);
    lv_dropdown_set_selected(s_mesh_prec, prec_index(s_mesh_cfg.position_precision));
    lv_obj_add_event_cb(s_mesh_prec, mesh_prec_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(psw, mesh_pos_cb, LV_EVENT_VALUE_CHANGED, NULL);
    /* No sync here: two of the three controls it greys out do not exist yet.
     * The call after the last of them is the one that can tell the truth. */
    radio_note(c, settings_d(D_MESH_POS_NOTE));

    /* When to send it. The plain timer, then movement on top of it. */
    lv_obj_t *er = settings_row(c, settings_d(D_MESH_POS_EVERY));
    s_mesh_every = settings_dropdown(er, 110);
    settings_dropdown_options(s_mesh_every, "15 min\n30 min\n1 h\n2 h\n4 h");
    lv_dropdown_set_selected(s_mesh_every, every_index(s_mesh_cfg.position_interval_s));
    lv_obj_add_event_cb(s_mesh_every, mesh_every_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *mr = settings_row(c, settings_d(D_MESH_POS_MOVE));
    s_mesh_smart = lv_switch_create(mr);
    if (s_mesh_cfg.position_smart) lv_obj_add_state(s_mesh_smart, LV_STATE_CHECKED);
    lv_obj_add_event_cb(s_mesh_smart, mesh_smart_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *dr = settings_row(c, settings_d(D_MESH_POS_DIST));
    s_mesh_dist = settings_dropdown(dr, 110);
    settings_dropdown_options(s_mesh_dist, "50 m\n100 m\n250 m\n500 m\n1 km");
    lv_dropdown_set_selected(s_mesh_dist, dist_index(s_mesh_cfg.position_min_distance_m));
    lv_obj_add_event_cb(s_mesh_dist, mesh_dist_cb, LV_EVENT_VALUE_CHANGED, NULL);
    mesh_pos_sync();
    radio_note(c, settings_d(D_MESH_POS_MOVE_NOTE));

    /* The channels themselves, before the sharing buttons that add to them. */
    settings_group_head(root, settings_d(D_MESH_CHANS));
    c = settings_card(root);
    lv_obj_t *cr2 = settings_row(c, settings_d(D_MESH_CHANS));
    lv_obj_set_clickable(cr2, true);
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
    lv_obj_t *sh = settings_stacked(c, settings_d(D_MESH_SHARE));
    lv_obj_t *sb = lv_button_create(sh);
    lv_obj_set_size(sb, LV_PCT(100), OS_CHIP_H);
    lv_obj_set_style_shadow_width(sb, 0, LV_PART_MAIN);
    lv_obj_t *sl = lv_label_create(sb);
    lv_label_set_text(sl, settings_d(D_MESH_SHARE_ADD));
    lv_obj_center(sl);
    lv_obj_add_event_cb(sb, mesh_share_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)1);
    lv_obj_t *rb = lv_button_create(sh);
    lv_obj_set_size(rb, LV_PCT(100), OS_CHIP_H);
    lv_obj_set_style_shadow_width(rb, 0, LV_PART_MAIN);
    lv_obj_t *rl = lv_label_create(rb);
    lv_label_set_text(rl, settings_d(D_MESH_SHARE_RADIO));
    lv_obj_center(rl);
    lv_obj_add_event_cb(rb, mesh_share_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)0);
    radio_note(c, settings_d(D_MESH_SHARE_NOTE));

    settings_mirror_start(root);
}
