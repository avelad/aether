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
#include "svc_air.h"
#include "svc_net.h"
#include "svc_scan.h"
#include "board.h"
#include "mesh_config.h"
#include "os_notify.h"
#include "svc_mesh.h"
#include "mesh_access.h"
#include "app_settings.h"
#include "esp_timer.h"
#include "mesh_presets.h"
#include "mesh_phy.h"
#include "esp_attr.h"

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
    os_svc_set_enabled(OS_SVC_TRACKERS, lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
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
    lv_obj_add_event_cb(sw, radio_cb, LV_EVENT_VALUE_CHANGED, (void *)(uintptr_t)r);
    settings_mirror_add(sw, MIRROR_SWITCH, read);
}

static void radio_note(lv_obj_t *c, const char *text)
{
    settings_hint(c, text);
}

/* Signal as bars, because dBm is a logarithmic scale most people cannot place.
 * The thresholds are the usual Wi-Fi ones: -55 is excellent, -67 is the floor
 * for video, -75 is workable, -85 is barely there. */
static const char *wifi_bars(float dbm)
{
    if (dbm >= -55.0f) {
        return AETHER_SYM_WIFI_4;
    }
    if (dbm >= -67.0f) {
        return AETHER_SYM_WIFI_3;
    }
    if (dbm >= -75.0f) {
        return AETHER_SYM_WIFI_2;
    }
    if (dbm >= -85.0f) {
        return AETHER_SYM_WIFI_1;
    }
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

static const scan_net_t *net_by_bssid(const uint8_t *bssid)
{
    /* Looked up by BSSID every time rather than held as a pointer: the table
     * is re-sorted and aged under us, so a pointer taken at build time is a
     * different network a second later, or freed. */
    const scan_net_table_t *t = svc_scan_networks();
    for (size_t i = 0; i < t->n; i++) {
        if (memcmp(t->e[i].bssid, bssid, 6) == 0) {
            return &t->e[i];
        }
    }
    return NULL;
}

static const scan_net_t *net_selected(void)
{
    return net_by_bssid(s_net_bssid);
}

/* The last minute of signal, drawn rather than tabulated: the shape is the
 * point — whether it is steady, drifting or bouncing — and no three numbers
 * carry that. Scaled to its own min/max, so a flat weak trace still reads as
 * flat instead of as a line at the bottom. */
static void spark_draw(lv_event_t *ev)
{
    lv_obj_t *o = lv_event_get_target(ev);
    lv_layer_t *layer = lv_event_get_layer(ev);
    /* Whose trace: the BSSID the screen that drew this box is about. */
    const scan_net_t *n = net_by_bssid(lv_event_get_user_data(ev));
    if (!n) {
        return;
    }

    int8_t h[SCAN_HIST_LEN];
    size_t cnt = scan_net_history(n, h, SCAN_HIST_LEN);
    if (cnt < 2) {
        return;
    }

    lv_area_t a;
    lv_obj_get_coords(o, &a);
    int32_t w = lv_area_get_width(&a);
    int32_t ht = lv_area_get_height(&a);

    int lo = h[0];
    int hi = h[0];
    for (size_t i = 1; i < cnt; i++) {
        if (h[i] < lo) {
            lo = h[i];
        }
        if (h[i] > hi) {
            hi = h[i];
        }
    }
    if (hi - lo < 6) {
        int mid = (hi + lo) / 2;
        lo = mid - 3;
        hi = mid + 3;
    }

    lv_draw_line_dsc_t l;
    lv_draw_line_dsc_init(&l);
    l.color = lv_color_hex(0x58a6ff);
    l.width = 2;
    l.opa = LV_OPA_COVER;
    l.round_start = l.round_end = 1;
    for (size_t i = 1; i < cnt; i++) {
        float x0 = (float)(i - 1) * (float)w / (float)(cnt - 1);
        float x1 = (float)i * (float)w / (float)(cnt - 1);
        float y0 = (float)ht - (float)(h[i - 1] - lo) * (float)ht / (float)(hi - lo);
        float y1 = (float)ht - (float)(h[i] - lo) * (float)ht / (float)(hi - lo);
        l.p1.x = (float)a.x1 + x0;
        l.p1.y = (float)a.y1 + y0;
        l.p2.x = (float)a.x1 + x1;
        l.p2.y = (float)a.y1 + y1;
        lv_draw_line(layer, &l);
    }
}

/* A small heading above a card, so "what the signal is doing" and "what the
 * network is" read as two answers rather than one list of nine rows. */

/* Seconds while that reads naturally, minutes once it does not. A network heard
 * for 2 400 s is one heard for 40 minutes, and only one of those is a fact
 * anybody can hold. */
static void duration_str(char *out, size_t cap, uint32_t secs)
{
    if (secs < 120) {
        snprintf(out, cap, "%lu s", (unsigned long)secs);
    } else {
        snprintf(out, cap, "%lu min", (unsigned long)(secs / 60));
    }
}

/* ==========================================================================
 * Joining a Wi-Fi network.
 *
 * One form whose shape follows the network's security (WIFI §3), then the
 * join's progress by phase and its result (WIFI §3.2, §3.3). Remote ID and
 * the station are exclusive at the toggle (WIFI §3.1), so nothing here warns.
 * ========================================================================== */

static lv_obj_t *s_wj_body;     /* swapped between form, progress and result */
static lv_obj_t *s_wj_pass;
static lv_timer_t *s_wj_tick;
static char s_wj_ssid[NET_SSID_MAX];
/* What was typed, kept across the rebuild that a failure causes.
 *
 * §3.3: the field KEEPS what was typed on a rejected password. Clearing it
 * punishes a one-letter slip, and on a twenty-character WPA key thumbed into a
 * small screen a one-letter slip is the norm, not the exception. The rebuild
 * destroys the textarea, so the text has to live somewhere else. */
static char s_wj_typed[NET_PASS_MAX];
static lv_obj_t *s_wj_ident;
static lv_obj_t *s_wj_user;
static lv_obj_t *s_wj_err;          /* Enterprise form only: a missing username */
static scan_cred_t s_wj_cred;
static bool s_wj_open;                     /* open, as opposed to OWE */
static char s_wj_ident_txt[NET_IDENT_MAX];
static char s_wj_user_txt[NET_IDENT_MAX];
/* Joined from the hidden-network form. "Not found" then most often means the
 * name was mistyped, which the visible-network wording rules out. */
static bool s_wj_hidden;

static void wj_build(lv_obj_t *parent);

static void wj_rebuild(void)
{
    if (s_wj_body == NULL) {
        return;
    }
    if (s_wj_pass != NULL) {
        snprintf(s_wj_typed, sizeof s_wj_typed, "%s", lv_textarea_get_text(s_wj_pass));
    }
    if (s_wj_ident != NULL) {
        snprintf(s_wj_ident_txt, sizeof s_wj_ident_txt, "%s", lv_textarea_get_text(s_wj_ident));
    }
    if (s_wj_user != NULL) {
        snprintf(s_wj_user_txt, sizeof s_wj_user_txt, "%s", lv_textarea_get_text(s_wj_user));
    }
    lv_obj_clean(s_wj_body);
    s_wj_pass = s_wj_ident = s_wj_user = s_wj_err = NULL;
    wj_build(s_wj_body);
    settings_refresh(s_wj_body);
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
    if (j.ssid[0] && strcmp(j.ssid, s_wj_ssid) != 0) {
        return;
    }
    /* Only when the phase actually moves. Rebuilding every tick would delete
     * the password field under the finger. */
    if (j.state != last) {
        last = j.state;
        wj_rebuild();
    }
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
        const char *pass = s_wj_pass ? lv_textarea_get_text(s_wj_pass) : "";
        const char *ident = s_wj_ident ? lv_textarea_get_text(s_wj_ident) : "";
        const char *user = s_wj_user ? lv_textarea_get_text(s_wj_user) : "";
        net_creds_put(s_wj_ssid, pass, ident, user, (uint32_t)time(NULL));
    }
    net_creds_set_auto(s_wj_ssid, on);
    net_creds_save();
}

static void wj_show_cb(lv_event_t *e)
{
    (void)e;
    if (s_wj_pass == NULL) {
        return;
    }
    const bool hidden = lv_textarea_get_password_mode(s_wj_pass);
    lv_textarea_set_password_mode(s_wj_pass, !hidden);
}

/* WHAT AN ENTERPRISE JOIN SENDS AS ITS USERNAME, or NULL when there is none.
 *
 * The username is what makes the join Enterprise at all (svc_net_wifi_join_eap),
 * so an empty one would go out as a personal join -- the EAP password offered
 * to the access point as its key. Most networks use one name for both fields,
 * so a lone identity stands in for it. */
static const char *ent_user(const char *ident, const char *user)
{
    if (user[0]) {
        return user;
    }
    if (ident[0]) {
        return ident;
    }
    return NULL;
}

static void wj_join_cb(lv_event_t *e)
{
    (void)e;
    const char *pass = s_wj_pass ? lv_textarea_get_text(s_wj_pass) : "";
    const char *ident = s_wj_ident ? lv_textarea_get_text(s_wj_ident) : "";
    const char *user = s_wj_user ? lv_textarea_get_text(s_wj_user) : "";
    if (s_wj_cred == SCAN_CRED_ENTERPRISE) {
        user = ent_user(ident, user);
        if (user == NULL) {
            if (s_wj_err) {
                lv_obj_set_hidden(s_wj_err, false);
            }
            return;
        }
    }
    os_input_hide();

    /* Remembered on the ATTEMPT, not on success. A password that was right and
     * a network that was out of range look identical from here, and making
     * somebody retype a correct password because the join failed for an
     * unrelated reason is the annoyance the store exists to remove. A wrong one
     * is overwritten by the next attempt. */
    net_creds_put(s_wj_ssid, pass, ident, user, (uint32_t)time(NULL));
    net_creds_save();

    svc_net_wifi_join_eap(s_wj_ssid, pass, ident, user);
    wj_rebuild();
}

static void wj_forget_cb(lv_event_t *e)
{
    (void)e;
    if (net_creds_forget(s_wj_ssid)) {
        net_creds_save();
    }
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
    case NET_JOIN_ASSOCIATING:
        return settings_d(D_WJ_ASSOC);
    case NET_JOIN_GETTING_IP:
        return settings_d(D_WJ_DHCP);
    default:
        return settings_d(D_WJ_DONE);
    }
}

static const char *wj_err_text(net_err_t e)
{
    switch (e) {
    case NET_ERR_BAD_PASSWORD:
        return settings_d(D_WJ_E_PASS);
    case NET_ERR_NOT_FOUND: {
        if (!s_wj_hidden) {
            return settings_d(D_WJ_E_NOTFOUND);
        }
        static char msg[160];
        snprintf(msg, sizeof msg, settings_d(D_WJ_E_NOTFOUND_H), s_wj_ssid);
        return msg;
    }
    case NET_ERR_NO_ADDRESS:
        return settings_d(D_WJ_E_NOADDR);
    case NET_ERR_CAPTIVE:
        return settings_d(D_WJ_E_CAPTIVE);
    case NET_ERR_COPROC:
        return settings_d(D_WJ_E_COPROC);
    default:
        return settings_d(D_WJ_E_OTHER);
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
    if (net_creds_auto(s_wj_ssid)) {
        lv_obj_add_state(sw, LV_STATE_CHECKED);
    }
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
        j.err = NET_ERR_NONE;
    }

    if (j.state == NET_JOIN_SWITCHING || j.state == NET_JOIN_ASSOCIATING || j.state == NET_JOIN_GETTING_IP) {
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
        lv_obj_set_flex_align(box, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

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
        if (!svc_net_wifi_status(&st)) {
            svc_net_get(&st);
        }
        lv_obj_t *c = settings_card(parent);
        settings_info_row(c, settings_d(D_WJ_DONE), st.ip[0] ? st.ip : "—");
        lv_obj_t *b = lv_button_create(settings_page_parent(parent));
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
        if (!retype) {
            return;
        }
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
        if (s_wj_ident_txt[0]) {
            lv_textarea_set_text(s_wj_ident, s_wj_ident_txt);
        }
        os_input_bind(s_wj_ident);

        lv_obj_t *ur = settings_row(c, settings_d(D_WJ_USER));
        s_wj_user = lv_textarea_create(ur);
        lv_obj_set_width(s_wj_user, 200);
        lv_textarea_set_one_line(s_wj_user, true);
        lv_textarea_set_max_length(s_wj_user, NET_IDENT_MAX - 1);
        if (s_wj_user_txt[0]) {
            lv_textarea_set_text(s_wj_user, s_wj_user_txt);
        }
        os_input_bind(s_wj_user);
    }

    lv_obj_t *r = settings_row(c, settings_d(D_WJ_PASS));
    s_wj_pass = lv_textarea_create(r);
    lv_obj_set_width(s_wj_pass, 170);
    lv_textarea_set_one_line(s_wj_pass, true);
    lv_textarea_set_password_mode(s_wj_pass, true);
    lv_textarea_set_max_length(s_wj_pass, NET_PASS_MAX - 1);
    if (s_wj_typed[0]) {
        lv_textarea_set_text(s_wj_pass, s_wj_typed);
    }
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

    if (s_wj_cred == SCAN_CRED_ENTERPRISE) {
        s_wj_err = lv_label_create(parent);
        lv_label_set_text(s_wj_err, settings_d(D_WH_E_USER));
        lv_label_set_long_mode(s_wj_err, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(s_wj_err, LV_PCT(100));
        lv_obj_set_style_text_font(s_wj_err, &aether_font_26, LV_PART_MAIN);
        lv_obj_set_style_text_color(s_wj_err, lv_color_hex(0xff9d9d), LV_PART_MAIN);
        lv_obj_set_style_pad_hor(s_wj_err, 4, LV_PART_MAIN);
        lv_obj_set_hidden(s_wj_err, true);
    }

    lv_obj_t *b = lv_button_create(settings_page_parent(parent));
    lv_obj_set_width(b, LV_PCT(100));
    lv_obj_set_style_bg_color(b, lv_color_hex(0x238636), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, wj_join_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bl = lv_label_create(b);
    lv_label_set_text(bl, settings_d(D_WJ_JOIN));
    lv_obj_center(bl);

    /* Said where the password is typed, not in a manual. */
    radio_note(parent, settings_d(D_WJ_AUTO_NOTE));
    if (s_wj_cred == SCAN_CRED_ENTERPRISE) {
        radio_note(parent, settings_d(D_WJ_ENT_NOTE));
    }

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
    lv_obj_t *c = settings_detail_root(root, s_wj_ssid);
    s_wj_body = c;
    wj_build(c);
    if (s_wj_tick) {
        lv_timer_delete(s_wj_tick);
    }
    s_wj_tick = lv_timer_create(wj_tick_cb, 250, NULL);
}

static void wj_destroy(void)
{
    if (s_wj_tick) {
        lv_timer_delete(s_wj_tick);
        s_wj_tick = NULL;
    }
    s_wj_body = NULL;
    s_wj_pass = s_wj_ident = s_wj_user = s_wj_err = NULL;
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
    if (cred == 2) {
        s_wj_cred = SCAN_CRED_ENTERPRISE;
    } else if (cred == 1) {
        s_wj_cred = SCAN_CRED_PSK;
    } else {
        s_wj_cred = SCAN_CRED_NONE;
    }
    s_wj_open = (cred == 0);
    s_wj_hidden = false;

    net_creds_load();
    const net_cred_t *saved = net_creds_find(s_wj_ssid);
    snprintf(s_wj_typed, sizeof s_wj_typed, "%s", saved ? saved->password : "");
    snprintf(s_wj_ident_txt, sizeof s_wj_ident_txt, "%s", saved ? saved->identity : "");
    snprintf(s_wj_user_txt, sizeof s_wj_user_txt, "%s", saved ? saved->username : "");

    const os_view_t v = {.on_create = wj_create, .on_destroy = wj_destroy};
    os_view_push(&v);
}

/* NO WARNING SCREEN BETWEEN A NETWORK AND ITS PASSWORD, ON PURPOSE.
 *
 * A full-screen warning standing between somebody and the thing they just
 * asked for is how people learn to tap through warnings without reading them.
 *
 * The cost is small anyway: a station stops the Wi-Fi survey and nothing else
 * -- Bluetooth carries on beside it. That is said on the Wi-Fi screen's own
 * note, where it can be read at leisure.
 *
 * wifi_join_open() is what the network rows call -- it sets up what the
 * form needs and pushes it directly. */
static void wifi_join_open(const scan_net_t *n)
{
    if (n == NULL) {
        return;
    }
    snprintf(s_wj_ssid, sizeof s_wj_ssid, "%s", n->ssid);
    s_wj_cred = scan_auth_credentials((scan_auth_t)n->auth);
    s_wj_open = scan_auth_is_open((scan_auth_t)n->auth);
    s_wj_hidden = false;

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
    const scan_net_t *n = net_selected();
    lv_obj_t *c = settings_detail_root(root, n && n->ssid[0] ? n->ssid : settings_d(D_HIDDEN));
    if (!n) {
        settings_info_row(c, settings_d(D_SIGNAL), "—");
        return;
    }
    /* Both the share code and the forget button below work off this. */
    snprintf(s_wj_ssid, sizeof s_wj_ssid, "%s", n->ssid);

    /* settings_detail_root() hands back a card already made, so the first heading has to
     * be moved above it rather than added before it. */
    settings_group_head(root, settings_d(D_SIGNAL));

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
    lv_obj_add_event_cb(sp, spark_draw, LV_EVENT_DRAW_MAIN, s_net_bssid);

    /* --- the network --- */
    settings_group_head(root, settings_d(D_NET));
    c = settings_card(root);
    settings_info_row(c, settings_d(D_SECURITY),
        scan_auth_is_open((scan_auth_t)n->auth) ? settings_d(D_OPEN_NET)
                                                : scan_auth_name((scan_auth_t)n->auth));
    snprintf(buf, sizeof buf, "%u", n->channel);
    settings_info_row(c, settings_d(D_CHANNEL), buf);
    settings_info_row(c, settings_d(D_BAND), "2,4 GHz");
    scan_phy_str(buf, sizeof buf, n->phy, n->sec);
    settings_info_row(c, settings_d(D_PHY), buf[0] ? buf : "—");
    snprintf(buf, sizeof buf, "%02X:%02X:%02X:%02X:%02X:%02X", n->bssid[0], n->bssid[1], n->bssid[2],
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
    if (scan_auth_is_open((scan_auth_t)n->auth)) {
        lv_obj_set_hidden(s_pass, true);
    }

    lv_obj_t *sb = lv_button_create(sc);
    lv_obj_set_width(sb, LV_PCT(100));
    lv_obj_set_style_bg_color(sb, lv_color_hex(0x1f6feb), LV_PART_MAIN);
    lv_obj_set_style_radius(sb, 10, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(sb, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(sb, share_net_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *sbl = lv_label_create(sb);
    lv_label_set_text(sbl, settings_d(D_SHARE_QR));
    lv_obj_center(sbl);

    /* NO JOIN BUTTON HERE. Tapping the network's own row is what joins it;
     * this screen is reached through the (i) beside that row, and it is for the
     * things you go looking for -- the BSSID, how long it has been heard,
     * whether to forget it.
     *
     * Forgetting lives here rather than in the password form: forgetting a
     * network by pretending to join it again is not a path anybody would
     * guess. */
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
    if (!svc_net_wifi_available()) {
        radio_note(root, settings_d(D_WJ_NOBACKEND));
    }
}

static void share_net_cb(lv_event_t *e)
{
    (void)e;
    const scan_net_t *n = net_selected();
    if (!n) {
        return;
    }

    bool open = scan_auth_is_open((scan_auth_t)n->auth);
    const char *pass = (!open && s_pass) ? lv_textarea_get_text(s_pass) : "";
    /* WPA covers WPA2 and WPA3 as far as every phone's parser is concerned;
     * WEP is the only other thing worth naming, and OWE takes no password but
     * is not "nopass" either -- it is encrypted, and saying otherwise would be
     * a lie about the traffic. */
    const char *sec = open ? "nopass" : "WPA";

    char payload[256];
    codes_payload_wifi(payload, sizeof payload, n->ssid[0] ? n->ssid : "", pass, sec, n->ssid[0] == 0);
    os_input_hide();
    os_codeview_show(payload, settings_d(D_SHARE_NET), n->ssid[0] ? n->ssid : settings_d(D_HIDDEN));
}

/* TAPPING A NETWORK JOINS IT. "Connect to this" is the common case and costs
 * one tap; "what is this" is the (i) beside the row. */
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
    os_view_t vw = {.on_create = net_info_create};
    os_view_push(&vw);
}

/* ONE NETWORK, TWO LINES. Signal on the left where the eye starts, the name
 * with what it is under it -- security and dBm -- and the (i) on the right.
 *
 * Two lines because the one-line row was a table of four columns (name,
 * padlock, dBm, bars) whose name column was whatever was left over, and a
 * 20-character SSID left nothing. The security is a word rather than a padlock
 * so "WPA2" and "WPA3" stop looking the same, and an open network says so in
 * the same place instead of by the absence of an icon. */
static lv_obj_t *net_row_base(
    lv_obj_t *card, const char *bars, uint32_t bars_col, const char *name, uint32_t name_col, const char *sub)
{
    lv_obj_t *r = lv_obj_create(card);
    lv_obj_set_width(r, LV_PCT(100));
    /* A HEIGHT, not a min-height: a flex row clamped from below keeps its
     * children at the top of the box (os_metrics.h). Two lines are 70 px. */
    lv_obj_set_height(r, OS_ROW_MIN);
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(r, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(r, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(r, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(r, 14, LV_PART_MAIN);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(r, false);

    lv_obj_t *ic = lv_label_create(r);
    lv_obj_set_width(ic, 32);
    lv_label_set_text(ic, bars);
    lv_obj_set_style_text_font(ic, &aether_icons_28, LV_PART_MAIN);
    lv_obj_set_style_text_color(ic, lv_color_hex(bars_col), LV_PART_MAIN);

    /* NOT CLICKABLE, or it swallows the tap on the name: LVGL containers are
     * clickable by default and the click does not bubble to the row. */
    lv_obj_t *col = lv_obj_create(r);
    lv_obj_set_clickable(col, false);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(col, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(col, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(col, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(col, 2, LV_PART_MAIN);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(col, false);

    lv_obj_t *nm = lv_label_create(col);
    lv_obj_set_width(nm, LV_PCT(100));
    lv_label_set_long_mode(nm, LV_LABEL_LONG_MODE_DOTS);
    lv_label_set_text(nm, name);
    lv_obj_set_style_text_font(nm, &aether_font_26, LV_PART_MAIN);   /* §7: body */
    lv_obj_set_style_text_color(nm, lv_color_hex(name_col), LV_PART_MAIN);

    lv_obj_t *sl = lv_label_create(col);
    lv_obj_set_width(sl, LV_PCT(100));
    lv_label_set_long_mode(sl, LV_LABEL_LONG_MODE_DOTS);
    lv_label_set_text(sl, sub);
    lv_obj_set_style_text_font(sl, &aether_font_20, LV_PART_MAIN);   /* §7: caption */
    lv_obj_set_style_text_color(sl, lv_color_hex(0x7d8590), LV_PART_MAIN);
    return r;
}

/* What a network is, in the words the second line uses. "Open" rather than
 * scan_auth_name()'s English, and never for OWE -- see scan_auth_is_open(). */
static const char *net_auth_word(const scan_net_t *n)
{
    return scan_auth_is_open((scan_auth_t)n->auth) ? settings_d(D_OPEN_SHORT)
                                                   : scan_auth_name((scan_auth_t)n->auth);
}

/* A hidden network is named by what it is not: its row opens the form that
 * asks for the name, with the security it was heard using already chosen. */
static void wh_open(scan_cred_t cred);

static void hidden_clicked(lv_event_t *e)
{
    const scan_net_t *n = lv_event_get_user_data(e);
    os_haptic_tick();
    wh_open(scan_auth_credentials((scan_auth_t)n->auth));
}

static void net_row(lv_obj_t *card, const scan_net_t *n)
{
    const bool hidden = n->ssid[0] == '\0';
    char sub[64];
    /* A hidden network has nothing else to be told apart by, so its channel
     * goes on the line too. */
    if (hidden) {
        snprintf(sub, sizeof sub, "%s · %d dBm · %s %u", net_auth_word(n), (int)lroundf(n->rssi.value),
            settings_d(D_CHANNEL), (unsigned)n->channel);
    } else {
        snprintf(sub, sizeof sub, "%s · %d dBm", net_auth_word(n), (int)lroundf(n->rssi.value));
    }

    lv_obj_t *r = net_row_base(card, wifi_bars(n->rssi.value), hidden ? 0x7d8590 : 0xe6edf3,
        hidden ? settings_d(D_HIDDEN) : n->ssid, hidden ? 0x8b949e : 0xe6edf3, sub);
    lv_obj_add_event_cb(r, hidden ? hidden_clicked : net_clicked, LV_EVENT_CLICKED, (void *)n);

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
            for (int j = 0; j < n; j++) {
                if (strcmp(out[j]->ssid, e->ssid) == 0) {
                    dup = j;
                    break;
                }
            }
            if (dup >= 0) {
                if (e->rssi.value > out[dup]->rssi.value) {
                    out[dup] = e;
                }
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
            const bool worse =
                (j_known != v_known) ? (!j_known && v_known) : (out[j]->rssi.value < v->rssi.value);
            if (!worse) {
                break;
            }
            out[j + 1] = out[j];
            j--;
        }
        out[j + 1] = v;
    }

    int known = 0;
    while (known < n && net_creds_find(out[known]->ssid) != NULL) {
        known++;
    }
    if (known_out) {
        *known_out = known;
    }
    return n;
}

/* --- Wi-Fi: the radio, the network it is on, and the ones it is not --------
 *
 * THREE THINGS, IN THE ORDER THEY ARE ASKED: is the radio on, which network is
 * it on, and what else is there. The network it is on is ONE CARD -- its name,
 * whether it is carrying the traffic, its address and signal -- and everything
 * else about it is one tap behind that card (cur_create()). Listing all seven
 * of its rows here pushed every other network off the first screen, which is
 * the screen people open to pick one.
 *
 * NOTHING IS REBUILT WHILE IT IS ON SCREEN. The card is always there and its
 * labels are rewritten on a timer, so it follows somebody walking out of range
 * without the rows jumping under their thumb. The network list is built once,
 * when the screen opens. */
static lv_obj_t *s_h_card, *s_h_disc, *s_h_icon, *s_h_title, *s_h_state, *s_h_sub, *s_h_chev;
static lv_timer_t *s_w_tick;

static void w_show(lv_obj_t *o, bool on)
{
    if (o == NULL) {
        return;
    }
    if (on) {
        lv_obj_set_hidden(o, false);
    } else {
        lv_obj_set_hidden(o, true);
    }
}

static void w_set(lv_obj_t *l, const char *t)
{
    if (l == NULL) {
        return;
    }
    const char *cur = lv_label_get_text(l);
    if (cur && strcmp(cur, t) == 0) {
        return;
    }
    lv_label_set_text(l, t);
}

static void w_colour(lv_obj_t *o, uint32_t hex, lv_style_selector_t part, bool bg)
{
    if (o == NULL) {
        return;
    }
    if (bg) {
        lv_obj_set_style_bg_color(o, lv_color_hex(hex), part);
    } else {
        lv_obj_set_style_text_color(o, lv_color_hex(hex), part);
    }
}

/* A plain container that lays its children out and takes no taps. LVGL
 * containers are clickable by default and a click does not bubble, so a
 * clickable wrapper inside a clickable card swallows the tap on its text. */
static lv_obj_t *w_box(lv_obj_t *parent, lv_flex_flow_t flow)
{
    lv_obj_t *b = lv_obj_create(parent);
    lv_obj_set_clickable(b, false);
    lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(b, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(b, flow);
    lv_obj_set_scrollable(b, false);
    return b;
}

static lv_obj_t *w_label(lv_obj_t *parent, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_label_set_text(l, "");
    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), LV_PART_MAIN);
    return l;
}

static lv_obj_t *w_button(lv_obj_t *parent, const char *text, uint32_t colour, uint32_t bg, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(settings_page_parent(parent));
    lv_obj_set_width(b, LV_PCT(100));
    lv_obj_set_height(b, OS_ROW_MIN);
    if (bg) {
        lv_obj_set_style_bg_color(b, lv_color_hex(bg), LV_PART_MAIN);
    } else {
        lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, LV_PART_MAIN);
    }
    lv_obj_set_style_radius(b, 14, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), LV_PART_MAIN);
    lv_obj_center(l);
    return b;
}

/* The strongest entry the scanner has under this name, or NULL. A hidden
 * network is never found this way: its beacons carry no name to match. */
static const scan_net_t *net_by_ssid(const char *ssid)
{
    if (ssid == NULL || ssid[0] == '\0') {
        return NULL;
    }
    const scan_net_table_t *t = svc_scan_networks();
    const scan_net_t *best = NULL;
    for (size_t i = 0; i < t->n; i++) {
        if (strcmp(t->e[i].ssid, ssid) == 0 && (best == NULL || t->e[i].rssi.value > best->rssi.value)) {
            best = &t->e[i];
        }
    }
    return best;
}

static bool join_busy(const net_join_t *j)
{
    return j->state == NET_JOIN_SWITCHING || j->state == NET_JOIN_ASSOCIATING ||
           j->state == NET_JOIN_GETTING_IP;
}

/* ==========================================================================
 * The network it is on, in full.
 *
 * Everything the list's card leaves out: the state, the signal and its last
 * minute, the link, what the scanner knows of the access point, the address,
 * and the three things that can be done to a joined network. The scanner's
 * rows (security, BSSID, the trace) only exist while the network is heard by
 * name, so a hidden one shows the rest without them.
 * ========================================================================== */

static char s_c_ssid[NET_SSID_MAX];
static uint8_t s_c_bssid[6];
static lv_obj_t *s_c_state, *s_c_sig, *s_c_bars, *s_c_spark, *s_c_link, *s_c_sec, *s_c_ap;
static lv_obj_t *s_c_addr_head, *s_c_addr, *s_c_ip, *s_c_mask, *s_c_gw, *s_c_dns;
static lv_obj_t *s_c_saved, *s_c_share, *s_c_disc, *s_c_forget;
static lv_timer_t *s_c_tick;

static void c_tick(lv_timer_t *t)
{
    (void)t;
    net_status_t w;
    net_status_t eth;
    memset(&w, 0, sizeof w);
    const bool up = svc_net_wifi_status(&w) && w.connected && strcmp(w.ssid, s_c_ssid) == 0;
    const bool eth_up = svc_net_eth_status(&eth) && eth.connected;

    char buf[64];
    if (!up) {
        w_set(s_c_state, settings_d(D_NO_CONN));
        w_colour(s_c_state, 0x7d8590, LV_PART_MAIN, false);
    } else {
        w_set(s_c_state, settings_d(eth_up ? D_STANDBY : D_IN_USE));
        w_colour(s_c_state, eth_up ? 0xd29922 : 0x3fb950, LV_PART_MAIN, false);
    }

    if (up) {
        snprintf(buf, sizeof buf, "%d dBm", (int)w.rssi);
    } else {
        snprintf(buf, sizeof buf, "—");
    }
    w_set(s_c_sig, buf);
    w_set(s_c_bars, up ? wifi_bars((float)w.rssi) : AETHER_SYM_WIFI_0);

    const char *phy = up ? settings_phy_name(w.phy) : "";
    if (phy[0] && w.channel) {
        snprintf(buf, sizeof buf, "%s · %s %u", phy, settings_d(D_CHANNEL), (unsigned)w.channel);
    } else if (up && w.channel) {
        snprintf(buf, sizeof buf, "%s %u", settings_d(D_CHANNEL), (unsigned)w.channel);
    } else {
        snprintf(buf, sizeof buf, "%s", phy[0] ? phy : "—");
    }
    w_set(s_c_link, buf);

    /* What the scanner heard, matched by name -- the station reports no BSSID,
     * and a hidden network is not in the table under any name. */
    const scan_net_t *n = net_by_ssid(s_c_ssid);
    w_show(lv_obj_get_parent(s_c_spark), n != NULL);
    w_show(lv_obj_get_parent(s_c_sec), n != NULL);
    w_show(lv_obj_get_parent(s_c_ap), n != NULL);
    if (n != NULL) {
        memcpy(s_c_bssid, n->bssid, 6);
        w_set(s_c_sec, net_auth_word(n));
        snprintf(buf, sizeof buf, "%02X:%02X:%02X:%02X:%02X:%02X", n->bssid[0], n->bssid[1], n->bssid[2],
            n->bssid[3], n->bssid[4], n->bssid[5]);
        w_set(s_c_ap, buf);
        lv_obj_invalidate(s_c_spark);
    }

    /* The address group goes as one when there is no address -- four rows of
     * "—" look broken rather than informative. */
    settings_group_visible(s_c_addr, up);
    w_show(s_c_addr_head, up);
    w_show(s_c_addr, up);
    if (up) {
        w_set(s_c_ip, w.ip[0] ? w.ip : "—");
        w_set(s_c_mask, w.netmask[0] ? w.netmask : "—");
        w_set(s_c_gw, w.gw[0] ? w.gw : "—");
        w_set(s_c_dns, w.dns[0] ? w.dns : "—");
    }

    const net_cred_t *cred = net_creds_find(s_c_ssid);
    w_show(s_c_saved, cred != NULL);
    /* A code needs the password, and an enterprise login does not fit in one:
     * the format every phone reads has no field for an identity. */
    w_show(s_c_share, cred != NULL && cred->identity[0] == '\0');
    w_show(s_c_disc, up);
    w_show(s_c_forget, cred != NULL);
}

static int rd_c_auto(void)
{
    return net_creds_auto(s_c_ssid);
}

static void c_auto_cb(lv_event_t *e)
{
    net_creds_set_auto(s_c_ssid, lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
    net_creds_save();
}

static void c_share_cb(lv_event_t *e)
{
    (void)e;
    const net_cred_t *cred = net_creds_find(s_c_ssid);
    if (cred == NULL) {
        return;
    }
    const scan_net_t *n = net_by_ssid(s_c_ssid);
    /* The same rule as the network screen's code -- see share_net_cb(). Not
     * heard by name means hidden, and the code says so, or a phone scanning it
     * would wait for a beacon that never names the network. */
    const bool open = n != NULL ? scan_auth_is_open((scan_auth_t)n->auth) : cred->password[0] == '\0';
    char payload[256];
    codes_payload_wifi(
        payload, sizeof payload, s_c_ssid, open ? "" : cred->password, open ? "nopass" : "WPA", n == NULL);
    os_codeview_show(payload, settings_d(D_SHARE_NET), s_c_ssid);
}

/* Both leave the screen: with the connection gone it has nothing left to show,
 * and the list underneath is where the next network is chosen. */
static void c_disc_cb(lv_event_t *e)
{
    (void)e;
    svc_net_wifi_disconnect();
    os_view_pop();
}

static void c_forget_cb(lv_event_t *e)
{
    (void)e;
    /* Disconnect first: forgetting the network you are on and staying on it is
     * a state nobody asked for, and it would rejoin from a password that is no
     * longer stored the moment the toggle moved. */
    net_status_t w;
    if (svc_net_wifi_status(&w) && strcmp(w.ssid, s_c_ssid) == 0) {
        svc_net_wifi_disconnect();
    }
    if (net_creds_forget(s_c_ssid)) {
        net_creds_save();
    }
    os_view_pop();
}

static void c_gone(lv_event_t *e)
{
    (void)e;
    if (s_c_tick) {
        lv_timer_delete(s_c_tick);
        s_c_tick = NULL;
    }
    s_c_state = s_c_sig = s_c_bars = s_c_spark = s_c_link = s_c_sec = s_c_ap = NULL;
    s_c_addr_head = s_c_addr = s_c_ip = s_c_mask = s_c_gw = s_c_dns = NULL;
    s_c_saved = s_c_share = s_c_disc = s_c_forget = NULL;
}

static void cur_create(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root, s_c_ssid);
    /* settings_detail_root() hands back a card already made, so the first
     * heading has to be moved above it rather than added before it. */
    settings_group_head(root, settings_d(D_CONNECTION));

    s_c_state = settings_value_row(c, settings_d(D_VDB_STATE), "…");

    lv_obj_t *sr = settings_row(c, settings_d(D_SIGNAL));
    lv_obj_t *sv = w_box(sr, LV_FLEX_FLOW_ROW);
    lv_obj_set_size(sv, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_column(sv, 10, LV_PART_MAIN);
    lv_obj_set_flex_align(sv, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_c_sig = lv_label_create(sv);
    lv_label_set_text(s_c_sig, "…");
    lv_obj_set_style_text_color(s_c_sig, lv_color_hex(0x7d8590), LV_PART_MAIN);
    s_c_bars = lv_label_create(sv);
    lv_label_set_text(s_c_bars, AETHER_SYM_WIFI_0);
    lv_obj_set_style_text_font(s_c_bars, &aether_icons_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_c_bars, lv_color_hex(0xe6edf3), LV_PART_MAIN);

    lv_obj_t *spr = settings_row(c, settings_d(D_LAST60));
    s_c_spark = lv_obj_create(spr);
    lv_obj_set_size(s_c_spark, 170, 34);
    lv_obj_set_style_bg_opa(s_c_spark, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_c_spark, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_c_spark, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(s_c_spark, false);
    lv_obj_set_clickable(s_c_spark, false);
    lv_obj_add_event_cb(s_c_spark, spark_draw, LV_EVENT_DRAW_MAIN, s_c_bssid);

    s_c_link = settings_value_row(c, settings_d(D_LINK), "…");
    s_c_sec = settings_value_row(c, settings_d(D_SECURITY), "…");
    s_c_ap = settings_value_row(c, settings_d(D_BSSID), "…");

    s_c_addr_head = settings_group_head(root, settings_d(D_ADDRESS));
    s_c_addr = settings_card(root);
    s_c_ip = settings_value_row(s_c_addr, settings_d(D_IPADDR), "…");
    s_c_mask = settings_value_row(s_c_addr, settings_d(D_NETMASK2), "…");
    s_c_gw = settings_value_row(s_c_addr, settings_d(D_ROUTER), "…");
    s_c_dns = settings_value_row(s_c_addr, settings_d(D_DNS), "…");

    /* What is kept about it: rejoining, and handing it to a phone. */
    s_c_saved = settings_card(root);
    lv_obj_t *ar = settings_row(s_c_saved, settings_d(D_AUTOJOIN_SHORT));
    lv_obj_t *sw = lv_switch_create(ar);
    lv_obj_add_event_cb(sw, c_auto_cb, LV_EVENT_VALUE_CHANGED, NULL);
    settings_mirror_add(sw, MIRROR_SWITCH, rd_c_auto);

    s_c_share = settings_row(s_c_saved, settings_d(D_SHARE_QR_NET));
    lv_obj_set_style_text_color(lv_obj_get_child(s_c_share, 0), lv_color_hex(0x4c8dff), LV_PART_MAIN);
    lv_obj_set_clickable(s_c_share, true);
    lv_obj_add_event_cb(s_c_share, c_share_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *qr = lv_label_create(s_c_share);
    lv_label_set_text(qr, AETHER_SYM_QR);
    lv_obj_set_style_text_font(qr, &aether_icons_28, LV_PART_MAIN);
    lv_obj_set_style_text_color(qr, lv_color_hex(0x4c8dff), LV_PART_MAIN);

    s_c_disc = w_button(root, settings_d(D_WJ_DISCONNECT), 0xe6edf3, 0x21262d, c_disc_cb);
    s_c_forget = w_button(root, settings_d(D_WJ_FORGET), 0xff9d9d, 0, c_forget_cb);

    c_tick(NULL);
    s_c_tick = lv_timer_create(c_tick, 1000, NULL);
    lv_obj_add_event_cb(root, c_gone, LV_EVENT_DELETE, NULL);
    settings_mirror_start(c);
}

static void cur_open(const char *ssid)
{
    snprintf(s_c_ssid, sizeof s_c_ssid, "%s", ssid);
    memset(s_c_bssid, 0, sizeof s_c_bssid);
    net_creds_load();
    const os_view_t v = {.on_create = cur_create};
    os_view_push(&v);
}

/* ==========================================================================
 * Joining a hidden network.
 *
 * A hidden network does not put its name in its beacons, so nothing the
 * scanner hears can be tapped to join it: the name has to be typed. The
 * co-processor asks for it by that name -- esp_wifi_connect() probes for the
 * configured SSID -- so a hidden network joins exactly as a visible one does
 * once the name is right, and is rejoined automatically the same way.
 *
 * The security is chosen rather than detected, because there is nothing to
 * detect it from until the network answers. A row the scanner heard as
 * "hidden" opens this form with what it heard already chosen.
 *
 * What happens after Join is the ordinary join screen, pushed on top: the same
 * phases, the same failures, and Back returns here with the name still typed.
 * ========================================================================== */

static lv_obj_t *s_wh_ssid, *s_wh_seg, *s_wh_pass, *s_wh_ident, *s_wh_user, *s_wh_auto;
static lv_obj_t *s_wh_pass_row, *s_wh_ident_row, *s_wh_user_row, *s_wh_err, *s_wh_ent_note;
static scan_cred_t s_wh_cred = SCAN_CRED_PSK;
static const char *s_wh_map[4];

static void wh_show_fields(void)
{
    w_show(s_wh_pass_row, s_wh_cred != SCAN_CRED_NONE);
    w_show(s_wh_ident_row, s_wh_cred == SCAN_CRED_ENTERPRISE);
    w_show(s_wh_user_row, s_wh_cred == SCAN_CRED_ENTERPRISE);
    w_show(s_wh_ent_note, s_wh_cred == SCAN_CRED_ENTERPRISE);
}

static void wh_seg_cb(lv_event_t *e)
{
    const uint32_t sel = lv_buttonmatrix_get_selected_button(lv_event_get_target(e));
    if (sel == 0) {
        s_wh_cred = SCAN_CRED_NONE;
    } else if (sel == 2) {
        s_wh_cred = SCAN_CRED_ENTERPRISE;
    } else {
        s_wh_cred = SCAN_CRED_PSK;
    }
    wh_show_fields();
}

static void wh_err(const char *text)
{
    if (s_wh_err == NULL) {
        return;
    }
    if (text == NULL) {
        w_show(s_wh_err, false);
        return;
    }
    lv_label_set_text(s_wh_err, text);
    w_show(s_wh_err, true);
}

static void wh_edit_cb(lv_event_t *e)
{
    (void)e;
    wh_err(NULL);
}

static void wh_reveal_cb(lv_event_t *e)
{
    (void)e;
    if (s_wh_pass == NULL) {
        return;
    }
    lv_textarea_set_password_mode(s_wh_pass, !lv_textarea_get_password_mode(s_wh_pass));
}

static void wh_join_cb(lv_event_t *e)
{
    (void)e;
    const char *ssid = lv_textarea_get_text(s_wh_ssid);
    /* Checked before anything is stored or sent: an empty name would be saved
     * as a network, and a name over 32 bytes is cut short by the radio into a
     * different name that will never answer. The limit is BYTES, so an "ñ"
     * costs two and the textarea's own character limit cannot enforce it. */
    if (ssid[0] == '\0') {
        wh_err(settings_d(D_WH_E_NAME));
        return;
    }
    if (strlen(ssid) > NET_SSID_MAX - 1) {
        wh_err(settings_d(D_WH_E_LONG));
        return;
    }
    wh_err(NULL);

    const bool ent = s_wh_cred == SCAN_CRED_ENTERPRISE;
    const char *pass = s_wh_cred == SCAN_CRED_NONE ? "" : lv_textarea_get_text(s_wh_pass);
    const char *ident = ent ? lv_textarea_get_text(s_wh_ident) : "";
    const char *user = ent ? lv_textarea_get_text(s_wh_user) : "";
    if (ent) {
        user = ent_user(ident, user);
        if (user == NULL) {
            wh_err(settings_d(D_WH_E_USER));
            return;
        }
    }

    snprintf(s_wj_ssid, sizeof s_wj_ssid, "%s", ssid);
    snprintf(s_wj_typed, sizeof s_wj_typed, "%s", pass);
    snprintf(s_wj_ident_txt, sizeof s_wj_ident_txt, "%s", ident);
    snprintf(s_wj_user_txt, sizeof s_wj_user_txt, "%s", user);
    s_wj_cred = s_wh_cred;
    s_wj_open = s_wh_cred == SCAN_CRED_NONE;
    s_wj_hidden = true;

    os_input_hide();
    /* Remembered on the attempt, as wj_join_cb() does and for the same reason:
     * a right password and an out-of-range network look the same from here. */
    net_creds_put(ssid, pass, ident, user, (uint32_t)time(NULL));
    net_creds_set_auto(ssid, lv_obj_has_state(s_wh_auto, LV_STATE_CHECKED));
    net_creds_save();
    svc_net_wifi_join_eap(ssid, pass, ident, user);

    const os_view_t v = {.on_create = wj_create, .on_destroy = wj_destroy};
    os_view_push(&v);
}

static lv_obj_t *wh_field(lv_obj_t *card, int label, int max_len, lv_obj_t **row_out)
{
    lv_obj_t *r = settings_row(card, settings_d(label));
    /* One label column for every field, so the boxes start at the same x
     * instead of wherever each language's word ends. */
    lv_obj_set_width(lv_obj_get_child(r, 0), 170);
    lv_label_set_long_mode(lv_obj_get_child(r, 0), LV_LABEL_LONG_MODE_DOTS);
    lv_obj_t *ta = lv_textarea_create(r);
    lv_obj_set_flex_grow(ta, 1);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_max_length(ta, (uint32_t)max_len);
    /* Literal text: an SSID, a password, an identity. os_input_bind() leaves
     * capitalisation off, which is what all three need. */
    os_input_bind(ta);
    if (row_out) {
        *row_out = r;
    }
    return ta;
}

static void wh_gone(lv_event_t *e)
{
    (void)e;
    s_wh_ssid = s_wh_seg = s_wh_pass = s_wh_ident = s_wh_user = s_wh_auto = NULL;
    s_wh_pass_row = s_wh_ident_row = s_wh_user_row = s_wh_err = s_wh_ent_note = NULL;
}

static void wh_create(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root, settings_d(D_JOIN_HIDDEN));

    s_wh_ssid = wh_field(c, D_WH_NAME, NET_SSID_MAX - 1, NULL);
    lv_textarea_set_placeholder_text(s_wh_ssid, settings_d(D_WH_NAME_HINT));
    lv_obj_add_event_cb(s_wh_ssid, wh_edit_cb, LV_EVENT_VALUE_CHANGED, NULL);

    /* Three choices, all visible, because the difference between them is what
     * the rest of the form looks like -- a dropdown would hide that until it
     * was opened. Stacked under its label so "Unternehmen" fits. */
    lv_obj_t *sr = settings_stacked(c, settings_d(D_SECURITY));
    s_wh_map[0] = settings_d(D_SEC_NONE);
    s_wh_map[1] = settings_d(D_SEC_PSK);
    s_wh_map[2] = settings_d(D_SEC_ENT);
    s_wh_map[3] = "";
    s_wh_seg = lv_buttonmatrix_create(sr);
    lv_buttonmatrix_set_map(s_wh_seg, s_wh_map);
    lv_buttonmatrix_set_button_ctrl_all(s_wh_seg, LV_BUTTONMATRIX_CTRL_CHECKABLE);
    lv_buttonmatrix_set_one_checked(s_wh_seg, true);
    uint32_t sel;
    if (s_wh_cred == SCAN_CRED_NONE) {
        sel = 0;
    } else if (s_wh_cred == SCAN_CRED_ENTERPRISE) {
        sel = 2;
    } else {
        sel = 1;
    }
    lv_buttonmatrix_set_button_ctrl(s_wh_seg, sel, LV_BUTTONMATRIX_CTRL_CHECKED);
    lv_obj_set_size(s_wh_seg, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_bg_color(s_wh_seg, lv_color_hex(0x0d1117), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_wh_seg, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_wh_seg, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_wh_seg, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_gap(s_wh_seg, 6, LV_PART_MAIN);
    lv_obj_set_style_text_font(s_wh_seg, &aether_font_20, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(s_wh_seg, lv_color_hex(0x161b22), LV_PART_ITEMS);
    lv_obj_set_style_text_color(s_wh_seg, lv_color_hex(0x8b949e), LV_PART_ITEMS);
    lv_obj_set_style_shadow_width(s_wh_seg, 0, LV_PART_ITEMS);
    lv_obj_set_style_border_width(s_wh_seg, 0, LV_PART_ITEMS);
    lv_obj_set_style_radius(s_wh_seg, 8, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(s_wh_seg, lv_color_hex(0x1f6feb), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_text_color(s_wh_seg, lv_color_hex(0xffffff), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_add_event_cb(s_wh_seg, wh_seg_cb, LV_EVENT_VALUE_CHANGED, NULL);

    s_wh_ident = wh_field(c, D_WJ_IDENT, NET_IDENT_MAX - 1, &s_wh_ident_row);
    s_wh_user = wh_field(c, D_WJ_USER, NET_IDENT_MAX - 1, &s_wh_user_row);
    s_wh_pass = wh_field(c, D_WJ_PASS, NET_PASS_MAX - 1, &s_wh_pass_row);
    lv_textarea_set_password_mode(s_wh_pass, true);
    lv_obj_t *sh = lv_button_create(s_wh_pass_row);
    lv_obj_set_height(sh, OS_ROW_MIN - 20);
    lv_obj_set_style_bg_opa(sh, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(sh, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(sh, wh_reveal_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *shl = lv_label_create(sh);
    lv_label_set_text(shl, settings_d(D_WJ_SHOW));
    lv_obj_set_style_text_color(shl, lv_color_hex(0x4c8dff), LV_PART_MAIN);
    lv_obj_center(shl);

    lv_obj_t *ar = settings_row(c, settings_d(D_WJ_AUTO));
    s_wh_auto = lv_switch_create(ar);

    /* Said where the mistake would be made: under the button, before it is. */
    s_wh_err = settings_note_create(root);
    lv_label_set_long_mode(s_wh_err, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_wh_err, LV_PCT(100));
    lv_obj_set_style_text_font(s_wh_err, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_wh_err, lv_color_hex(0xff9d9d), LV_PART_MAIN);
    lv_obj_set_style_pad_hor(s_wh_err, 4, LV_PART_MAIN);
    w_show(s_wh_err, false);

    w_button(root, settings_d(D_WJ_JOIN), 0xffffff, 0x238636, wh_join_cb);
    settings_hint(root, settings_d(D_WH_NOTE));
    settings_hint(root, settings_d(D_WJ_AUTO_NOTE));
    s_wh_ent_note = settings_note_create(root);
    lv_label_set_text(s_wh_ent_note, settings_d(D_WJ_ENT_NOTE));

    wh_show_fields();
    lv_obj_add_event_cb(root, wh_gone, LV_EVENT_DELETE, NULL);
}

static void wh_open(scan_cred_t cred)
{
    s_wh_cred = cred;
    const os_view_t v = {.on_create = wh_create};
    os_view_push(&v);
}

static void wh_row_cb(lv_event_t *e)
{
    (void)e;
    os_haptic_tick();
    wh_open(SCAN_CRED_PSK);
}

/* ==========================================================================
 * The list.
 * ========================================================================== */

/* Saved networks that are not in the air right now. Copied by value: the
 * credentials table is re-read from NVS by other screens, and a pointer into it
 * could name a different network by the time the row is tapped. */
static char s_away[NET_CREDS_MAX][NET_SSID_MAX];

static void away_clicked(lv_event_t *e)
{
    const char *ssid = lv_event_get_user_data(e);
    const net_cred_t *c = net_creds_find(ssid);
    if (c == NULL) {
        return;
    }
    os_haptic_tick();
    /* What was saved says what the form needs: an identity means enterprise,
     * a password means a key, neither means an open network. */
    int cred;
    if (c->identity[0]) {
        cred = 2;
    } else if (c->password[0]) {
        cred = 1;
    } else {
        cred = 0;
    }
    app_settings_open_wifi_join(ssid, cred);
}

static void hero_clicked(lv_event_t *e)
{
    (void)e;
    net_status_t st;
    if (!svc_net_wifi_status(&st) || !st.connected) {
        return;
    }
    os_haptic_tick();
    cur_open(st.ssid);
}

/* The card at the top: where the radio is, in one look. */
static void hero_build(lv_obj_t *root)
{
    s_h_card = settings_card(root);
    lv_obj_set_clickable(s_h_card, true);
    lv_obj_add_event_cb(s_h_card, hero_clicked, LV_EVENT_CLICKED, NULL);

    /* §2's comfortable target: it is the one control on this screen people
     * reach for while walking towards the router. A height, not a minimum --
     * see os_metrics.h. */
    lv_obj_t *r = w_box(s_h_card, LV_FLEX_FLOW_ROW);
    lv_obj_set_size(r, LV_PCT(100), OS_TOUCH_COMFY + 8);
    lv_obj_set_style_pad_column(r, 18, LV_PART_MAIN);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    s_h_disc = w_box(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_size(s_h_disc, 56, 56);
    lv_obj_set_style_radius(s_h_disc, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_h_disc, LV_OPA_COVER, LV_PART_MAIN);
    /* A flex parent places its children itself, so the glyph is centred by
     * the flex alignment -- lv_obj_center() would do nothing here. */
    lv_obj_set_flex_align(s_h_disc, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_h_icon = lv_label_create(s_h_disc);
    lv_obj_set_style_text_font(s_h_icon, &aether_icons_28, LV_PART_MAIN);
    lv_label_set_text(s_h_icon, AETHER_SYM_WIFI_0);

    lv_obj_t *col = w_box(r, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_row(col, 2, LV_PART_MAIN);
    s_h_title = w_label(col, &aether_font_32, 0xe6edf3);   /* §7: title */
    s_h_state = w_label(col, &aether_font_20, 0x3fb950);
    s_h_sub = w_label(col, &aether_font_20, 0x7d8590);

    s_h_chev = lv_label_create(r);
    lv_label_set_text(s_h_chev, LV_SYMBOL_RIGHT);
    lv_obj_set_style_text_color(s_h_chev, lv_color_hex(0x484f58), LV_PART_MAIN);
}

static void hero_tick(void)
{
    net_status_t wifi;
    net_status_t eth;
    memset(&wifi, 0, sizeof wifi);
    const bool up = svc_net_wifi_status(&wifi) && wifi.connected;
    const bool eth_up = svc_net_eth_status(&eth) && eth.connected;
    net_join_t j;
    svc_net_wifi_join_state(&j);

    char buf[96];
    uint32_t card = 0x161b22;
    uint32_t disc = 0x21262d;
    uint32_t icon = 0x7d8590;
    const char *glyph = AETHER_SYM_WIFI_0;

    if (up) {
        /* CONNECTED, AND WHETHER IT IS CARRYING ANYTHING. Associated and idle
         * because a cable is in is the state that confuses people, so it says
         * so in amber and names the reason. */
        card = 0x10241a;
        disc = 0x1a3d29;
        icon = 0x3fb950;
        glyph = wifi_bars((float)wifi.rssi);
        w_set(s_h_title, wifi.ssid);
        snprintf(
            buf, sizeof buf, "%s · %s", settings_d(D_WJ_DONE), settings_d(eth_up ? D_STANDBY : D_IN_USE));
        w_set(s_h_state, buf);
        w_colour(s_h_state, eth_up ? 0xd29922 : 0x3fb950, LV_PART_MAIN, false);
        if (eth_up) {
            snprintf(buf, sizeof buf, "%s", settings_d(D_ETH_FIRST));
        } else if (wifi.channel) {
            snprintf(buf, sizeof buf, "%s · %d dBm · %s %u", wifi.ip[0] ? wifi.ip : "—", (int)wifi.rssi,
                settings_d(D_CHANNEL), (unsigned)wifi.channel);
        } else {
            snprintf(buf, sizeof buf, "%s · %d dBm", wifi.ip[0] ? wifi.ip : "—", (int)wifi.rssi);
        }
        w_set(s_h_sub, buf);
    } else if (join_busy(&j)) {
        /* Somebody is joining, or the toggle is rejoining on its own -- the
         * phase, not just a spinner, as on the join screen. */
        icon = 0x58a6ff;
        w_set(s_h_title, j.ssid);
        w_set(s_h_state, wj_phase_text(j.state));
        w_colour(s_h_state, 0x58a6ff, LV_PART_MAIN, false);
        w_set(s_h_sub, "");
    } else if (!os_radio_on(OS_RADIO_WIFI)) {
        w_set(s_h_title, settings_d(D_WIFI_OFF));
        w_set(s_h_state, "");
        w_set(s_h_sub, settings_d(D_WIFI_OFF_SUB));
    } else {
        w_set(s_h_title, settings_d(D_NO_CONN));
        w_set(s_h_state, "");
        w_set(s_h_sub, settings_d(D_PICK_NET));
    }
    w_show(s_h_state, lv_label_get_text(s_h_state)[0] != '\0');
    w_show(s_h_sub, lv_label_get_text(s_h_sub)[0] != '\0');
    w_show(s_h_chev, up);

    w_colour(s_h_card, card, LV_PART_MAIN, true);
    w_colour(s_h_disc, disc, LV_PART_MAIN, true);
    w_colour(s_h_icon, icon, LV_PART_MAIN, false);
    w_set(s_h_icon, glyph);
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
    hero_tick();
}

static void w_gone(lv_event_t *e)
{
    (void)e;
    if (s_w_tick) {
        lv_timer_delete(s_w_tick);
        s_w_tick = NULL;
    }
    s_h_card = s_h_disc = s_h_icon = s_h_title = s_h_state = s_h_sub = s_h_chev = NULL;
}

void settings_wifi_detail(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root, settings_d(D_WIFI));
    radio_switch(c, D_WIFI, OS_RADIO_WIFI, settings_rd_wifi);

    net_creds_load();
    hero_build(root);

    /* The network the card already shows is not listed again below it. */
    net_status_t cur;
    memset(&cur, 0, sizeof cur);
    const bool joined = svc_net_wifi_status(&cur) && cur.connected;

    /* The networks around you, from the scanner, which has them whichever mode
     * the co-processor is in -- but not in the order it heard them. See
     * net_list() for what that order costs. */
    const scan_net_t *view[24];
    int known = 0;
    const int shown = net_list(view, (int)(sizeof view / sizeof view[0]), &known);

    /* Saved and not heard: a hidden network is always one of these, because
     * its beacons never carry the name it was saved under. */
    int away = 0;
    for (int i = net_creds_count() - 1; i >= 0 && away < NET_CREDS_MAX; i--) {
        const net_cred_t *cr = net_creds_at(i);
        if (cr == NULL || cr->ssid[0] == '\0') {
            continue;
        }
        if (joined && strcmp(cr->ssid, cur.ssid) == 0) {
            continue;
        }
        bool heard = false;
        for (int k = 0; k < known && !heard; k++) {
            heard = strcmp(view[k]->ssid, cr->ssid) == 0;
        }
        if (heard) {
            continue;
        }
        snprintf(s_away[away++], NET_SSID_MAX, "%s", cr->ssid);
    }

    int known_rows = away;
    for (int i = 0; i < known; i++) {
        if (!(joined && strcmp(view[i]->ssid, cur.ssid) == 0)) {
            known_rows++;
        }
    }

    if (known_rows > 0) {
        settings_group_head(root, settings_d(D_KNOWN_NETS));
        lv_obj_t *kc = settings_card(root);
        for (int i = 0; i < known; i++) {
            if (!(joined && strcmp(view[i]->ssid, cur.ssid) == 0)) {
                net_row(kc, view[i]);
            }
        }
        char sub[64];
        snprintf(sub, sizeof sub, "%s · %s", settings_d(D_SAVED_NET), settings_d(D_AWAY));
        for (int i = 0; i < away; i++) {
            lv_obj_t *r = net_row_base(kc, AETHER_SYM_WIFI_0, 0x484f58, s_away[i], 0xe6edf3, sub);
            lv_obj_add_event_cb(r, away_clicked, LV_EVENT_CLICKED, s_away[i]);
        }
    }

    /* Always there, if only for its last row: a hidden network is joined from
     * here whether or not anything else is in range. */
    settings_group_head(root, settings_d(D_OTHER_NETS));
    lv_obj_t *lc = settings_card(root);
    for (int i = known; i < shown; i++) {
        if (!(joined && strcmp(view[i]->ssid, cur.ssid) == 0)) {
            net_row(lc, view[i]);
        }
    }
    lv_obj_t *hr = settings_row(lc, settings_d(D_JOIN_HIDDEN));
    lv_obj_t *hl = lv_obj_get_child(hr, 0);
    lv_obj_set_style_text_color(hl, lv_color_hex(0x4c8dff), LV_PART_MAIN);
    lv_obj_set_flex_grow(hl, 1);
    lv_obj_t *plus = lv_label_create(hr);
    lv_label_set_text(plus, AETHER_SYM_ADD);
    lv_obj_set_style_text_font(plus, &aether_icons_28, LV_PART_MAIN);
    lv_obj_set_style_text_color(plus, lv_color_hex(0x4c8dff), LV_PART_MAIN);
    lv_obj_move_to_index(plus, 0);
    lv_obj_set_width(plus, 32);
    lv_obj_set_style_pad_column(hr, 14, LV_PART_MAIN);
    lv_obj_set_flex_align(hr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_clickable(hr, true);
    lv_obj_add_event_cb(hr, wh_row_cb, LV_EVENT_CLICKED, NULL);

    radio_note(root, settings_d(D_WIFI_NOTE));

    w_tick(NULL);
    s_w_tick = lv_timer_create(w_tick, 1000, NULL);
    lv_obj_add_event_cb(root, w_gone, LV_EVENT_DELETE, NULL);
    settings_mirror_start(c);
}

void settings_bt_detail(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root, settings_d(D_BT));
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

    settings_ble_section(root);

    settings_mirror_start(c);
}

/* --- Air traffic --------------------------------------------------------
 *
 * The same two controls as the app's «What to listen to» sheet: Remote ID,
 * which the co-processor runs beside anything else and which is remembered,
 * and -- only where an LR2021 is fitted -- its one choice, which is not. */
const char *settings_traffic_lr_name(int lr)
{
    switch (lr) {
    case SVC_AIR_LR_ADSB:
        return "ADS-B";
    case SVC_AIR_LR_FSK:
        return settings_d(D_TRAFFIC_FSK);
    case SVC_AIR_LR_FANET:
        return "FANET";
    default:
        return settings_d(D_TRAFFIC_NONE);
    }
}

static const char *lr_check(svc_air_lr_t lr)
{
    return svc_air_lr() == lr ? LV_SYMBOL_OK : "";
}
static const char *lr_check_off(void)
{
    return lr_check(SVC_AIR_LR_OFF);
}
static const char *lr_check_adsb(void)
{
    return lr_check(SVC_AIR_LR_ADSB);
}
static const char *lr_check_fsk(void)
{
    return lr_check(SVC_AIR_LR_FSK);
}
static const char *lr_check_fanet(void)
{
    return lr_check(SVC_AIR_LR_FANET);
}

static void traffic_lr_cb(lv_event_t *e)
{
    svc_air_set_lr((svc_air_lr_t)(intptr_t)lv_event_get_user_data(e));
}

#if SETTINGS_HAS_SX1262
#include "app_settings_i18n_S.inc"

/* settings_d(), for the strings that name the LoRa radio. */
static const char *traffic_lr_d(int d_id, int s_id)
{
    if (board_lora_kind() != BOARD_LORA_SX1262) {
        return settings_d(d_id);
    }
    const char *s = S_STR[os_i18n_lang()][s_id];
    return s ? s : S_STR[OS_LANG_EN][s_id];
}
#else
#define traffic_lr_d(d_id, s_id) settings_d(d_id)
#endif

void settings_traffic_detail(lv_obj_t *root)
{
    /* Two blocks drawn alike, one per radio: a heading, the card, and the
     * sentence under it. With no LR2021 there is one block and nothing to
     * tell apart, so no heading: the card and its sentence, as Bluetooth's. */
    const bool lr = svc_air_lr_available();
    lv_obj_t *c = settings_detail_root(root, settings_page_name(settings_traffic_detail));
    if (lr) {
        settings_group_head(root, settings_d(D_TRAFFIC_COPROC));
        /* settings_detail_root made the first card; the head belongs above it. */
    }
    radio_switch(c, D_RID_BG, OS_RADIO_RID, settings_rd_rid);
    settings_hint(root, settings_d(D_RID_NOTE));
    if (lr) {
        settings_group_head(root, traffic_lr_d(D_TRAFFIC_LR, S_TRAFFIC_LR));
        lv_obj_t *lc = settings_card(root);
        static const svc_air_lr_t ORDER[] = {
            SVC_AIR_LR_OFF, SVC_AIR_LR_ADSB, SVC_AIR_LR_FSK, SVC_AIR_LR_FANET};
        static const char *(*const CHECK[])(void) = {
            lr_check_off, lr_check_adsb, lr_check_fsk, lr_check_fanet};
        for (size_t i = 0; i < sizeof ORDER / sizeof ORDER[0]; i++) {
#if SETTINGS_HAS_SX1262
            /* The SX1262 hears ADS-B alone (board.h). */
            if (board_lora_kind() == BOARD_LORA_SX1262 && ORDER[i] != SVC_AIR_LR_OFF &&
                ORDER[i] != SVC_AIR_LR_ADSB) {
                continue;
            }
#endif
            lv_obj_t *row = settings_row(lc, settings_traffic_lr_name(ORDER[i]));
            lv_obj_set_clickable(row, true);
            lv_obj_add_event_cb(row, traffic_lr_cb, LV_EVENT_CLICKED, (void *)(intptr_t)ORDER[i]);
            lv_obj_t *check = lv_label_create(row);
            lv_obj_set_style_text_color(check, lv_color_hex(0x4c8dff), LV_PART_MAIN);
            lv_label_set_text(check, CHECK[i]());
            settings_mirror_add_text(check, CHECK[i]);
        }
        settings_hint(root, traffic_lr_d(D_TRAFFIC_LR_NOTE, S_TRAFFIC_LR_NOTE));
    }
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
 * Every parameter shown under the selected profile is DERIVED, never typed. The bandwidth,
 * spreading factor, coding rate and frequency all come from mesh_presets[] and
 * the firmware's own slot arithmetic, so the line cannot drift from what the
 * radio would actually be configured with.
 */
EXT_RAM_BSS_ATTR static mesh_config_t s_mesh_cfg;
static lv_obj_t *s_mesh_params;
static lv_obj_t *s_mesh_region_dd;
static lv_obj_t *s_mesh_profile_dd;
static uint8_t s_mesh_region_options[8];
typedef struct {
    uint8_t community;
    uint8_t index;
} mesh_profile_option_t;
static mesh_profile_option_t s_mesh_profile_options[32];
static size_t s_mesh_region_count, s_mesh_profile_count;

/* The airtime rows, refreshed once a second while the screen is open. */
static lv_obj_t *s_air_value, *s_air_bar, *s_air_detail, *s_air_util, *s_air_note;
static lv_timer_t *s_air_timer;
static lv_obj_t *s_air_tx, *s_air_state, *s_air_hops, *s_air_learning;

static void mesh_detail_forget(void)
{
    s_mesh_params = NULL;
    s_mesh_region_dd = s_mesh_profile_dd = NULL;
    s_mesh_region_count = s_mesh_profile_count = 0;
    s_air_value = s_air_bar = s_air_detail = s_air_util = s_air_note = NULL;
    s_air_tx = s_air_state = s_air_hops = s_air_learning = NULL;
}

static void mesh_detail_gone(lv_event_t *e)
{
    (void)e;
    if (s_air_timer) {
        lv_timer_delete(s_air_timer);
        s_air_timer = NULL;
    }
    mesh_detail_forget();
}

static bool mesh_region_visible(const mesh_region_t *region)
{
    const board_lora_kind_t kind = board_lora_kind();
    if (!region || kind == BOARD_LORA_NONE) {
        return false;
    }
    if ((uint8_t)region->code == MESH_REGION_LORA_24 && kind != BOARD_LORA_LR2021) {
        return false;
    }
    return board_lora_supports_region((uint8_t)region->code);
}

static bool mesh_preset_visible(uint8_t region, const mesh_preset_t *preset)
{
    if (!mesh_region_preset_allowed(region, preset)) {
        return false;
    }
    const mesh_region_t *r = mesh_region_by_code(region);
    const uint32_t bw = mesh_preset_bandwidth_for_region(preset, region);
    if (!r || !bw) {
        return false;
    }
    if (region == MESH_REGION_LORA_24 && bw != 406250u && bw != 812500u) {
        return false;
    }
    const uint32_t center = r->start_hz + (r->end_hz - r->start_hz) / 2u;
    return board_lora_supports_bandwidth(center, bw);
}

/* Appends the region's community profiles this radio can tune. */
static void community_options(char *opts, size_t size, size_t used, uint8_t region)
{
    for (size_t i = 0; i < mesh_community_profile_count && s_mesh_profile_count < 32; i++) {
        const mesh_community_profile_t *p = &mesh_community_profiles[i];
        if ((uint8_t)p->region != region) {
            continue;
        }
        if (!mesh_region_visible(mesh_region_by_code((uint8_t)p->region))) {
            continue;
        }
        const mesh_preset_t *modem = mesh_preset_by_name(p->modem_preset);
        const uint32_t bw =
            p->use_preset ? mesh_preset_bandwidth_for_region(modem, p->region) : p->bandwidth_hz;
        const uint32_t freq = p->override_freq_hz ? p->override_freq_hz
                                                  : mesh_region_freq_hz(p->region, bw, p->slot ? p->slot : 1);
        if (!modem || !board_lora_supports_bandwidth(freq, bw)) {
            continue;
        }
        s_mesh_profile_options[s_mesh_profile_count++] =
            (mesh_profile_option_t){.community = 1, .index = (uint8_t)i};
        used += (size_t)snprintf(opts + used, size - used, "%s%s \302\267 %s", used ? "\n" : "", p->name,
            settings_d(D_MESH_COMMUNITY_TAG));
    }
}

/* The option that matches the configured preset or community profile. */
static uint32_t profile_selected(void)
{
    uint32_t selected = 0;
    for (size_t i = 0; i < s_mesh_profile_count; i++) {
        const mesh_profile_option_t option = s_mesh_profile_options[i];
        if (option.community) {
            const mesh_community_profile_t *p = &mesh_community_profiles[option.index];
            if (strcmp(p->name, s_mesh_cfg.community_profile) == 0) {
                selected = (uint32_t)i;
            }
        } else if (!s_mesh_cfg.community_profile[0]) {
            const mesh_preset_t *p = &mesh_presets[option.index];
            if (strcmp(p->name, s_mesh_cfg.preset) == 0) {
                selected = (uint32_t)i;
            }
        }
    }
    return selected;
}

static void mesh_radio_refresh_options(void)
{
    if (!s_mesh_region_dd || !s_mesh_profile_dd) {
        return;
    }
    char opts[768];
    size_t used = 0;
    s_mesh_region_count = 0;
    for (size_t i = 0; i < mesh_region_count && s_mesh_region_count < 8; i++) {
        const mesh_region_t *r = &mesh_regions[i];
        if (!mesh_region_visible(r)) {
            continue;
        }
        s_mesh_region_options[s_mesh_region_count++] = (uint8_t)r->code;
        used += (size_t)snprintf(opts + used, sizeof opts - used, "%s%s", used ? "\n" : "", r->name);
    }
    settings_dropdown_options(s_mesh_region_dd, s_mesh_region_count ? opts : "");
    uint32_t region_sel = 0;
    for (size_t i = 0; i < s_mesh_region_count; i++) {
        if (s_mesh_region_options[i] == s_mesh_cfg.region) {
            region_sel = (uint32_t)i;
        }
    }
    if (s_mesh_region_count) {
        lv_dropdown_set_selected(s_mesh_region_dd, region_sel);
    }

    const uint8_t region = s_mesh_region_count ? s_mesh_region_options[region_sel] : s_mesh_cfg.region;
    used = 0;
    s_mesh_profile_count = 0;
    for (size_t i = 0; i < mesh_preset_count && s_mesh_profile_count < 24; i++) {
        if (!mesh_preset_visible(region, &mesh_presets[i])) {
            continue;
        }
        s_mesh_profile_options[s_mesh_profile_count++] =
            (mesh_profile_option_t){.community = 0, .index = (uint8_t)i};
        used +=
            (size_t)snprintf(opts + used, sizeof opts - used, "%s%s", used ? "\n" : "", mesh_presets[i].name);
    }
    community_options(opts, sizeof opts, used, region);
    settings_dropdown_options(s_mesh_profile_dd, s_mesh_profile_count ? opts : "");
    uint32_t selected = profile_selected();
    if (s_mesh_profile_count) {
        lv_dropdown_set_selected(s_mesh_profile_dd, selected);
    }
}

/* Show the effective modem values and a pinned slot below the selected profile.
 * The community name in the selector remains separate from protocol fields. */
static void mesh_params_text(char *out, size_t cap, const mesh_config_t *cfg)
{
    const uint32_t bw_hz = mesh_config_bandwidth_hz(cfg);
    const uint8_t sf = mesh_config_spread_factor(cfg);
    const uint8_t cr = mesh_config_coding_rate(cfg);
    const uint32_t hz = mesh_config_frequency_hz(cfg);
    if (!hz || !bw_hz || !sf || !cr) {
        snprintf(out, cap, "-");
        return;
    }

    char bw[16];
    if (bw_hz % 1000 == 0) {
        snprintf(bw, sizeof bw, "%u kHz", (unsigned)(bw_hz / 1000));
    } else {
        /* 62 500 Hz is 62.5 kHz, and rounding it to 62 or 63 would print a
         * bandwidth that does not exist. */
        snprintf(bw, sizeof bw, "%u.%u kHz", (unsigned)(bw_hz / 1000), (unsigned)((bw_hz % 1000) / 100));
    }

    char frequency[24];
    snprintf(frequency, sizeof frequency, "%u.%06u", (unsigned)(hz / 1000000u), (unsigned)(hz % 1000000u));
    size_t frequency_len = strlen(frequency);
    while (frequency_len && frequency[frequency_len - 1] == '0') {
        frequency[--frequency_len] = '\0';
    }
    if (frequency_len && frequency[frequency_len - 1] == '.') {
        frequency[--frequency_len] = '\0';
    }

    if (cfg->slot) {
        snprintf(out, cap,
            "%s " LV_SYMBOL_BULLET " SF%u " LV_SYMBOL_BULLET " CR 4/%u " LV_SYMBOL_BULLET
            " %s MHz " LV_SYMBOL_BULLET " Slot %u",
            bw, sf, cr, frequency, cfg->slot);
    } else {
        snprintf(out, cap,
            "%s " LV_SYMBOL_BULLET " SF%u " LV_SYMBOL_BULLET " CR 4/%u " LV_SYMBOL_BULLET " %s MHz", bw, sf,
            cr, frequency);
    }
}

static void mesh_params_refresh(void)
{
    if (s_mesh_params == NULL) {
        return;
    }
    char line[96];
    mesh_params_text(line, sizeof line, &s_mesh_cfg);
    lv_label_set_text(s_mesh_params, line);
}

static void mesh_profile_cb(lv_event_t *e)
{
    const uint32_t i = lv_dropdown_get_selected(lv_event_get_target(e));
    if (i >= s_mesh_profile_count) {
        return;
    }
    const mesh_profile_option_t option = s_mesh_profile_options[i];
    if (option.community) {
        const mesh_community_profile_t *profile = &mesh_community_profiles[option.index];
        if (!board_lora_supports_region((uint8_t)profile->region) ||
            !mesh_config_apply_community(&s_mesh_cfg, profile->name)) {
            return;
        }
    } else {
        const mesh_preset_t *preset = &mesh_presets[option.index];
        snprintf(s_mesh_cfg.preset, sizeof s_mesh_cfg.preset, "%s", preset->name);
        s_mesh_cfg.community_profile[0] = '\0';
        s_mesh_cfg.use_preset = true;
        s_mesh_cfg.bandwidth_hz = 0;
        s_mesh_cfg.spread_factor = 0;
        s_mesh_cfg.coding_rate = 0;
        s_mesh_cfg.slot = preset->slot;
        s_mesh_cfg.override_freq_hz = 0;
        /* Channel hashes follow canonical modem names, not display labels. */
        mesh_config_reprepare(&s_mesh_cfg);
    }
    if (mesh_config_save(&s_mesh_cfg)) {
        svc_mesh_reconfigure();
    }
    mesh_radio_refresh_options();
    mesh_params_refresh();
}

static void mesh_region_cb(lv_event_t *e)
{
    const uint32_t i = lv_dropdown_get_selected(lv_event_get_target(e));
    if (i >= s_mesh_region_count) {
        return;
    }
    const uint8_t region = s_mesh_region_options[i];
    const mesh_preset_t *preset = mesh_region_default_preset(region);
    if (!preset || !mesh_preset_visible(region, preset)) {
        preset = NULL;
        for (size_t p = 0; p < mesh_preset_count; p++) {
            if (mesh_preset_visible(region, &mesh_presets[p])) {
                preset = &mesh_presets[p];
                break;
            }
        }
    }
    if (!preset) {
        return;
    }
    s_mesh_cfg.region = region;
    snprintf(s_mesh_cfg.preset, sizeof s_mesh_cfg.preset, "%s", preset->name);
    s_mesh_cfg.community_profile[0] = '\0';
    s_mesh_cfg.use_preset = true;
    s_mesh_cfg.bandwidth_hz = s_mesh_cfg.spread_factor = s_mesh_cfg.coding_rate = 0;
    s_mesh_cfg.slot = 0;
    s_mesh_cfg.override_freq_hz = 0;
    mesh_config_reprepare(&s_mesh_cfg);
    if (mesh_config_save(&s_mesh_cfg)) {
        svc_mesh_reconfigure();
    }
    mesh_radio_refresh_options();
    mesh_params_refresh();
}

static void mesh_hops_cb(lv_event_t *e)
{
    s_mesh_cfg.hop_limit = (uint8_t)lv_dropdown_get_selected(lv_event_get_target(e));
    if (mesh_config_save(&s_mesh_cfg)) {
        svc_mesh_air_configure(&s_mesh_cfg);
    }
}

static void mesh_policy_cb(lv_event_t *e)
{
    const bool hops = (uintptr_t)lv_event_get_user_data(e) != 0;
    mesh_config_t cfg;
    mesh_config_load(&cfg);
    const bool enabled = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    if (hops) {
        cfg.adaptive_hops = enabled;
    } else {
        cfg.congestion_control = enabled;
    }
    if (mesh_config_save(&cfg)) {
        s_mesh_cfg = cfg;
        svc_mesh_air_configure(&cfg);
    } else {
        if (enabled) {
            lv_obj_remove_state(lv_event_get_target(e), LV_STATE_CHECKED);
        } else {
            lv_obj_add_state(lv_event_get_target(e), LV_STATE_CHECKED);
        }
    }
}
static void mesh_policy_row_cb(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_user_data(e);
    if (lv_obj_has_state(sw, LV_STATE_CHECKED)) {
        lv_obj_remove_state(sw, LV_STATE_CHECKED);
    } else {
        lv_obj_add_state(sw, LV_STATE_CHECKED);
    }
    lv_obj_send_event(sw, LV_EVENT_VALUE_CHANGED, NULL);
}
static void mesh_policy_switch(lv_obj_t *card, int label, bool checked, bool hops)
{
    lv_obj_t *row = settings_row(card, settings_d(label));
    lv_obj_t *sw = lv_switch_create(row);
    lv_obj_set_size(sw, 88, 48);
    lv_obj_set_ext_click_area(sw, 20);
    if (checked) {
        lv_obj_add_state(sw, LV_STATE_CHECKED);
    }
    lv_obj_add_event_cb(sw, mesh_policy_cb, LV_EVENT_VALUE_CHANGED, (void *)(uintptr_t)hops);
    lv_obj_set_clickable(row, true);
    lv_obj_add_event_cb(row, mesh_policy_row_cb, LV_EVENT_CLICKED, sw);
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
 * room, amber from 80 %, red once spent. The percentage uses the active region’s budget. */
static void mesh_air_tick(lv_timer_t *t)
{
    (void)t;
    static board_lora_kind_t last_kind = BOARD_LORA_NONE;
    static board_lora_ant_t last_ant = BOARD_ANT_INTERNAL;
    const board_lora_kind_t kind = board_lora_kind();
    const board_lora_ant_t antenna = board_lora_antenna();
    if ((kind != last_kind || antenna != last_ant) && s_mesh_region_dd) {
        last_kind = kind;
        last_ant = antenna;
        mesh_radio_refresh_options();
    }
    if (s_air_value == NULL) {
        return;
    }
    svc_mesh_stats_t st;
    svc_mesh_stats(&st);
    const uint32_t limit = st.airtime_limit_ms ? st.airtime_limit_ms : 360000u;
    const uint32_t spent = st.airtime_ms > limit ? limit : st.airtime_ms;
    const uint32_t pct = (uint32_t)(((uint64_t)spent * 100u) / limit);
    uint32_t colour;
    if (pct >= 100) {
        colour = 0xe5484d;
    } else if (pct >= 80) {
        colour = 0xf0b429;
    } else {
        colour = 0x2f9e44;
    }

    char buf[160];
    /* Whole seconds, rounded up: a first short packet reads "1 s", never
     * "0 s" beside a bar that has started to fill. */
    snprintf(buf, sizeof buf, "%u s", (unsigned)((st.airtime_ms + 999u) / 1000u));
    lv_label_set_text(s_air_value, buf);
    lv_obj_set_style_text_color(s_air_value, lv_color_hex(pct >= 80 ? colour : 0xe6edf3), LV_PART_MAIN);

    lv_bar_set_value(s_air_bar, (int32_t)pct, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_air_bar, lv_color_hex(colour), LV_PART_INDICATOR);

    char of[96];
    snprintf(of, sizeof of, settings_d(D_MESH_AIRTIME_OF), (unsigned)(limit / 1000u));
    snprintf(buf, sizeof buf, "%u %% %s", (unsigned)pct, of);
    lv_label_set_text(s_air_detail, buf);

    snprintf(buf, sizeof buf, "%u %% " LV_SYMBOL_BULLET " %s", (unsigned)(st.channel_util_pct + 0.5f),
        settings_d(D_MESH_LAST_MIN));
    lv_label_set_text(s_air_util, buf);
    snprintf(buf, sizeof buf, "%.2f %%", (double)st.tx_util_pct);
    lv_label_set_text(s_air_tx, buf);
    int state;
    if (!st.configured) {
        state = D_MESH_STATUS_OFF;
    } else if (st.waiting_channel) {
        state = D_MESH_TX_WAIT;
    } else if (st.last_tx_state == MESH_ACCESS_EXPIRED) {
        state = D_MESH_TX_EXPIRED;
    } else if (st.last_tx_state == MESH_ACCESS_DUTY) {
        state = D_MESH_AIRTIME_SPENT;
    } else if (st.last_tx_state == MESH_ACCESS_FAILED) {
        state = D_MESH_TX_FAILED;
    } else {
        state = D_MESH_TX_READY;
    }
    lv_label_set_text(s_air_state, settings_d(state));
    snprintf(buf, sizeof buf, settings_d(D_MESH_HOPS_EFFECTIVE),
        (unsigned)(st.configured ? st.automatic_hops : s_mesh_cfg.hop_limit),
        (unsigned)(st.configured ? st.maximum_hops : s_mesh_cfg.hop_limit));
    lv_label_set_text(s_air_hops, buf);
    lv_obj_set_hidden(s_air_learning, !st.configured || st.hops_warm || !s_mesh_cfg.adaptive_hops);

    int note_id;
    if (pct >= 100) {
        note_id = D_MESH_AIRTIME_SPENT;
    } else if (pct >= 80) {
        note_id = D_MESH_AIRTIME_HIGH;
    } else {
        note_id = D_MESH_AIRTIME_NOTE;
    }
    lv_label_set_text(s_air_note, settings_d(note_id));
    lv_obj_set_style_text_color(s_air_note, lv_color_hex(pct >= 80 ? colour : 0x7d8590), LV_PART_MAIN);
}

void settings_mesh_detail(lv_obj_t *root)
{
    mesh_detail_forget();
    mesh_config_load(&s_mesh_cfg);
    lv_obj_add_event_cb(root, mesh_detail_gone, LV_EVENT_DELETE, NULL);

    lv_obj_t *c = settings_detail_root(root, settings_page_name(settings_mesh_detail));
    radio_switch(c, D_MESH_BG, OS_RADIO_MESH, settings_rd_mesh);
    settings_hint(c, settings_d(D_MESH_NOTE));

    /* NO LIVE RADIO READOUT. The node list and the messages show the mesh is
     * heard; a panel of counters repainting once a second is a debug view on
     * a settings screen everybody else has to scroll past. svc_mesh_stats()
     * is there for an investigation. */

    settings_group_head(root, settings_d(D_MESH_RADIO));
    c = settings_card(root);
    lv_obj_t *rr = settings_row(c, settings_d(D_MESH_REGION));
    s_mesh_region_dd = settings_dropdown(rr, 180);
    lv_obj_add_event_cb(s_mesh_region_dd, mesh_region_cb, LV_EVENT_VALUE_CHANGED, NULL);
    radio_note(c, settings_d(D_MESH_RF_NOTE));

    lv_obj_t *pr = settings_row(c, settings_d(D_MESH_PRESET));
    s_mesh_profile_dd = settings_dropdown(pr, 250);
    lv_obj_add_event_cb(s_mesh_profile_dd, mesh_profile_cb, LV_EVENT_VALUE_CHANGED, NULL);
    mesh_radio_refresh_options();

    s_mesh_params = lv_label_create(c);
    lv_obj_set_style_text_color(s_mesh_params, lv_color_hex(0x6e7681), 0);
    lv_obj_set_width(s_mesh_params, LV_PCT(100));
    lv_label_set_long_mode(s_mesh_params, LV_LABEL_LONG_MODE_WRAP);
    mesh_params_refresh();
    /* Saving another profile swaps the channel set (mesh_config_save()), so
     * the choice is safe to make and the note says so before it is made. */
    radio_note(c, settings_d(D_MESH_PROFILE_KEEPS));

    lv_obj_t *hr = settings_row(c, settings_d(D_MESH_HOPS));
    lv_obj_t *hd = settings_dropdown(hr, 90);
    settings_dropdown_options(hd, "0\n1\n2\n3\n4\n5\n6\n7");
    lv_dropdown_set_selected(hd, s_mesh_cfg.hop_limit);
    lv_obj_add_event_cb(hd, mesh_hops_cb, LV_EVENT_VALUE_CHANGED, NULL);

    settings_group_head(root, settings_d(D_MESH_TX_STATE));
    c = settings_card(root);
    settings_hint(c, settings_d(D_MESH_CAD));
    settings_hint(c, settings_d(D_MESH_CAD_AUTO));
    mesh_policy_switch(c, D_MESH_CONGESTION, s_mesh_cfg.congestion_control, false);
    mesh_policy_switch(c, D_MESH_AUTO_HOPS, s_mesh_cfg.adaptive_hops, true);
    radio_note(c, settings_d(D_MESH_ROUTINE_NOTE));
    s_air_hops = lv_label_create(c);
    lv_obj_set_width(s_air_hops, LV_PCT(100));
    lv_label_set_long_mode(s_air_hops, LV_LABEL_LONG_MODE_WRAP);
    s_air_learning = lv_label_create(c);
    lv_label_set_text(s_air_learning, settings_d(D_MESH_HOPS_LEARNING));
    lv_obj_set_width(s_air_learning, LV_PCT(100));
    lv_label_set_long_mode(s_air_learning, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(s_air_learning, &aether_font_20, 0);

    settings_group_head(root, settings_d(D_MESH_AIRTIME));
    c = settings_card(root);
    {
        char pw[64];
        const uint32_t frequency = mesh_config_frequency_hz(&s_mesh_cfg);
        const int8_t tx_power = board_lora_max_power_dbm_for_frequency(frequency);
        snprintf(pw, sizeof pw, "%d dBm", tx_power);
        settings_info_row(c, settings_d(D_MESH_POWER), pw);
        radio_note(c, settings_d(D_MESH_POWER_NOTE));
        if (s_mesh_cfg.region == MESH_REGION_EU_866) {
            radio_note(c, settings_d(D_MESH_TX_BLOCKED));
        }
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
    s_air_tx = settings_value_row(c, settings_d(D_MESH_TX_UTIL), "");
    s_air_state = lv_label_create(c);
    lv_obj_set_width(s_air_state, LV_PCT(100));
    lv_label_set_long_mode(s_air_state, LV_LABEL_LONG_MODE_WRAP);
    s_air_note = lv_label_create(c);
    lv_label_set_long_mode(s_air_note, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_air_note, LV_PCT(100));
    lv_obj_set_style_text_font(s_air_note, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(s_air_note, 10, LV_PART_MAIN);
    mesh_air_tick(NULL);
    if (s_air_timer) {
        lv_timer_delete(s_air_timer);
    }
    s_air_timer = lv_timer_create(mesh_air_tick, 1000, NULL);

    settings_mirror_start(root);
}
