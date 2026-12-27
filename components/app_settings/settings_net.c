/*
 * Settings › Red — the two ways this device reaches the internet, and the chip
 * one of them runs on.
 *
 * THE SHAPE IS THE ONE THAT WAS CHOSEN FROM THREE. A short list that carries
 * only state, and a screen behind each transport carrying the numbers. The
 * alternative that put the active connection's numbers on the list itself read
 * better in a mockup and reorganised itself under the finger every time a cable
 * moved, which is exactly what a screen showing live values must not do.
 *
 * NOTHING HERE IS EVER REBUILT WHILE IT IS ON SCREEN. Every value that can
 * change is a label written once and rewritten on a one-second timer -- see
 * settings_value_row(). Clearing a card and building it again is what loses a
 * scroll position, and on the screens that have a text field it is what deletes
 * the field under somebody's finger.
 *
 * THE CABLE WINS AND THE SCREEN SAYS SO. svc_net_get() merges the two and
 * answers Ethernet whenever it has an address, because a cable shares its
 * medium with nothing and is the steadier of the two; the routing agrees
 * rather than being told separately (see route_prio in net_hosted.c). What was missing was anywhere that said it out
 * loud, so both rows carry "in use" or "standing by" rather than leaving
 * somebody to deduce it from two addresses.
 */
#include <stdio.h>
#include <string.h>

#include "settings_internal.h"
#include "svc_adsb.h"

#include "os_core.h"
#include "os_palette.h"
#include "os_svc.h"
#include "svc_net.h"
#ifndef AETHER_SIM
#include "sdkconfig.h"
#endif
#if defined(AETHER_SIM) || (defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4) && \
                               defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2))
#define SETTINGS_USB 1
#include "settings_usb.h"
#endif

/* Everything on these two screens is read again on this beat. One second is
 * slower than a person can notice a stale address and fast enough that pulling
 * the cable out feels like it did something. */
#define TICK_MS 1000

/* --- shared bits -------------------------------------------------------- */

const char *settings_phy_name(uint8_t phy)
{
    /* NAMED, NEVER RATED. There is no bit rate to show: esp_wifi reports the
     * negotiated PHY mode and nothing else, and the figure a phone displays is
     * its last frame's rate, out of an MCS that IDF does not expose. A ceiling
     * derived from the mode would be a number nobody could act on and everybody
     * would read as their speed. */
    switch (phy) {
    case NET_PHY_LR:
        return "802.11 LR";
    case NET_PHY_11B:
        return "802.11b";
    case NET_PHY_11G:
        return "802.11g";
    case NET_PHY_11A:
        return "802.11a";
    case NET_PHY_HT20:
        return "802.11n HT20";
    case NET_PHY_HT40:
        return "802.11n HT40";
    case NET_PHY_HE20:
        return "802.11ax HE20";
    case NET_PHY_VHT20:
        return "802.11ac VHT20";
    default:
        return "";
    }
}

static void set_text(lv_obj_t *l, const char *s)
{
    /* Only when it differs. LVGL invalidates on every set_text, and rewriting
     * fourteen identical labels a second is fourteen redraws a second of a
     * screen that has not changed. */
    if (l == NULL) {
        return;
    }
    const char *cur = lv_label_get_text(l);
    if (cur != NULL && strcmp(cur, s) == 0) {
        return;
    }
    lv_label_set_text(l, s);
}

/* A "—" for every address field when there is nothing to put in them. Written
 * out rather than left stale: a screen still showing the address it had before
 * the cable came out is a screen lying about the hardware. */
static void set_addrs(lv_obj_t *ip, lv_obj_t *mask, lv_obj_t *gw, lv_obj_t *dns, const net_status_t *st)
{
    const bool up = st != NULL && st->connected;
    set_text(ip, up && st->ip[0] ? st->ip : "—");
    set_text(mask, up && st->netmask[0] ? st->netmask : "—");
    set_text(gw, up && st->gw[0] ? st->gw : "—");
    set_text(dns, up && st->dns[0] ? st->dns : "—");
}

/* ==========================================================================
 * Red — the list.
 * ========================================================================== */

static lv_obj_t *s_eth_state, *s_wifi_state;
static lv_timer_t *s_list_tick;

static void eth_summary(char *out, size_t cap, const net_status_t *eth, bool on)
{
#if SETTINGS_USB
    if (settings_usb_supported() && !eth->connected) {
        snprintf(out, cap, "%s", settings_usb_eth_state());
        return;
    }
#endif
    if (!on) {
        snprintf(out, cap, "%s", settings_d(D_OFF_STATE));
        return;
    }
    if (!eth->connected) {
        snprintf(out, cap, "%s", settings_d(D_NO_CABLE));
        return;
    }
    if (eth->speed_mbps) {
        snprintf(out, cap, "%s · %u Mbit/s", settings_d(D_IN_USE), (unsigned)eth->speed_mbps);
    } else {
        snprintf(out, cap, "%s", settings_d(D_IN_USE));
    }
}

static void wifi_summary(char *out, size_t cap, const net_status_t *wifi, bool eth_up, bool on)
{
    if (!on) {
        snprintf(out, cap, "%s", settings_d(D_OFF_STATE));
        return;
    }
    if (!wifi->connected) {
        snprintf(out, cap, "%s", settings_d(D_NO_CONN));
        return;
    }
    /* Associated and not carrying anything is a real state and the one that
     * confuses people: the Wi-Fi is up, it has an address, and nothing is going
     * through it because the cable is in. */
    snprintf(out, cap, "%s · %s", wifi->ssid, eth_up ? settings_d(D_STANDBY) : settings_d(D_IN_USE));
}

static void list_tick(lv_timer_t *t)
{
    (void)t;
    net_status_t eth;
    net_status_t wifi;
    const bool have_eth = svc_net_eth_status(&eth);
    memset(&wifi, 0, sizeof wifi);
    svc_net_wifi_status(&wifi);

    char buf[64];
    eth_summary(buf, sizeof buf, &eth, have_eth);
    set_text(s_eth_state, buf);
    wifi_summary(buf, sizeof buf, &wifi, have_eth && eth.connected, os_radio_on(OS_RADIO_WIFI));
    set_text(s_wifi_state, buf);
}

static void list_gone(lv_event_t *e)
{
    (void)e;
    if (s_list_tick) {
        lv_timer_delete(s_list_tick);
        s_list_tick = NULL;
    }
    s_eth_state = s_wifi_state = NULL;
}

static void open_eth(lv_event_t *e)
{
    (void)e;
    const os_view_t v = {.on_create = settings_eth_detail};
    os_view_push(&v);
}
static void open_wifi(lv_event_t *e)
{
    (void)e;
    const os_view_t v = {.on_create = settings_wifi_detail};
    os_view_push(&v);
}
static void open_vendors(lv_event_t *e)
{
    (void)e;
    const os_view_t v = {.on_create = settings_vendor_detail};
    os_view_push(&v);
}
static void open_aircraft(lv_event_t *e)
{
    (void)e;
    const os_view_t v = {.on_create = settings_aircraft_detail};
    os_view_push(&v);
}

/* The mark that says a row goes somewhere. Same glyph and same grey the
 * settings list itself uses, so a row here reads as navigable for the same
 * reason those do -- a row with no affordance is a row people do not press. */
static void chevron(lv_obj_t *row)
{
    lv_obj_t *ch = lv_label_create(row);
    lv_label_set_text(ch, LV_SYMBOL_RIGHT);
    lv_obj_set_style_text_color(ch, lv_color_hex(OS_C_FAINT), LV_PART_MAIN);
    /* OUT OF THE FLOW, OR FLEX PLACES IT. The two transport rows are flex
     * COLUMNS -- a name with a live line under it -- so a chevron added to one
     * became a third line, left-aligned under the status text, and lv_obj_align
     * did nothing because a flex parent positions its children itself.
     * IGNORE_LAYOUT is what takes it out of that and lets the align stand. */
    lv_obj_set_ignore_layout(ch, true);
    lv_obj_align(ch, LV_ALIGN_RIGHT_MID, 0, 0);
}

/* One row: a name, a live line under it, and a chevron. */
static lv_obj_t *link_row(lv_obj_t *card, const char *name, lv_event_cb_t cb)
{
    /* settings_stacked() hands back the ROW, with the name already in it, so
     * the live line is a second child of the same row rather than of a wrapper
     * that does not exist. */
    lv_obj_t *r = settings_stacked(card, name);
    lv_obj_t *st = lv_label_create(r);
    lv_obj_set_style_text_color(st, lv_color_hex(OS_C_DIM), LV_PART_MAIN);
    lv_label_set_text(st, "…");

    lv_obj_set_clickable(r, true);
    lv_obj_add_event_cb(r, cb, LV_EVENT_CLICKED, NULL);
    chevron(r);
    return st;
}

void settings_net_detail(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root, settings_page_name(settings_net_detail));

    s_eth_state = link_row(c, settings_d(D_ETH), open_eth);
    s_wifi_state = link_row(c, settings_d(D_WIFI), open_wifi);

    settings_hint(root, settings_d(D_NET_PRIORITY));

    lv_obj_t *c2 = settings_card(root);
    /* The co-processor's firmware is the Updates app's, beside the system's
     * own -- one place for "change the firmware", whichever chip it is. */
    /* The manufacturer tables come off the network and their only failure is
     * not having one, so they live with the transports rather than three
     * sections away from the thing that fetches them. */
    lv_obj_t *r2 = settings_row(c2, settings_d(D_VDB));
    lv_obj_set_clickable(r2, true);
    lv_obj_add_event_cb(r2, open_vendors, LV_EVENT_CLICKED, NULL);
    chevron(r2);
    /* The ADS-B aircraft database is the same kind of table, fetched the same
     * way -- and only where an LR2021 can hear 1090 MHz. */
    if (svc_adsb_available()) {
        lv_obj_t *r3 = settings_row(c2, settings_d(D_ADB));
        lv_obj_set_clickable(r3, true);
        lv_obj_add_event_cb(r3, open_aircraft, LV_EVENT_CLICKED, NULL);
        chevron(r3);
    }

    list_tick(NULL);
    s_list_tick = lv_timer_create(list_tick, TICK_MS, NULL);
    lv_obj_add_event_cb(root, list_gone, LV_EVENT_DELETE, NULL);
}

/* ==========================================================================
 * Ethernet.
 * ========================================================================== */

static lv_obj_t *s_e_state, *s_e_speed, *s_e_ip, *s_e_mask, *s_e_gw, *s_e_dns;
/* The whole address group, hidden as one when there is nothing to put in it. */
static lv_obj_t *s_e_addr_head, *s_e_addr_card;
static lv_timer_t *s_eth_tick;

static void eth_cb(lv_event_t *e)
{
    svc_net_eth_enable(lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
}
static int rd_eth(void)
{
    return svc_net_eth_enabled();
}

static void eth_tick(lv_timer_t *t)
{
    (void)t;
    net_status_t st;
    const bool on = svc_net_eth_status(&st);

    /* FOUR ROWS OF "—" IS NOT INFORMATION. Without a link there is no address
     * to show and no address there ever was, so the group goes rather than
     * standing there empty. Hidden, never destroyed -- the pointers stay valid
     * and the card comes straight back when a cable does. */
    const bool has_addr = on && st.connected;
    if (s_e_addr_head) {
        if (has_addr) {
            lv_obj_set_hidden(s_e_addr_head, false);
        } else {
            lv_obj_set_hidden(s_e_addr_head, true);
        }
    }
    settings_group_visible(s_e_addr_card, has_addr);
    if (s_e_addr_card) {
        if (has_addr) {
            lv_obj_set_hidden(s_e_addr_card, false);
        } else {
            lv_obj_set_hidden(s_e_addr_card, true);
        }
    }

    if (!on) {
        set_text(s_e_state, settings_d(D_OFF_STATE));
        set_text(s_e_speed, "—");
        return;
    }
    set_text(s_e_state, st.connected ? settings_d(D_CP_CONN) : settings_d(D_NO_CABLE));
#if SETTINGS_USB
    if (settings_usb_supported()) {
        set_text(s_e_state, settings_usb_eth_state());
    }
#endif

    /* The negotiated pair, and it is a real one: auto-negotiation settles again
     * on every plug-in and does not have to settle the same way twice. */
    if (st.connected && st.speed_mbps) {
        char buf[48];
        snprintf(buf, sizeof buf, "%u Mbit/s · %s", (unsigned)st.speed_mbps,
            st.full_duplex ? settings_d(D_DUPLEX_FULL) : settings_d(D_DUPLEX_HALF));
        set_text(s_e_speed, buf);
    } else {
        set_text(s_e_speed, "—");
    }
    set_addrs(s_e_ip, s_e_mask, s_e_gw, s_e_dns, &st);
}

static void eth_gone(lv_event_t *e)
{
    (void)e;
    if (s_eth_tick) {
        lv_timer_delete(s_eth_tick);
        s_eth_tick = NULL;
    }
    s_e_state = s_e_speed = s_e_ip = s_e_mask = s_e_gw = s_e_dns = NULL;
    s_e_addr_head = s_e_addr_card = NULL;
}

void settings_eth_detail(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root, settings_d(D_ETH));

    lv_obj_t *row = settings_row(c, settings_d(D_ETH));
    lv_obj_t *sw = lv_switch_create(row);
    lv_obj_add_event_cb(sw, eth_cb, LV_EVENT_VALUE_CHANGED, NULL);
    settings_mirror_add(sw, MIRROR_SWITCH, rd_eth);
#if SETTINGS_USB
    settings_hint(root, settings_usb_supported() ? settings_usb_eth_off_note() : settings_d(D_ETH_OFF_NOTE));
#else
    settings_hint(root, settings_d(D_ETH_OFF_NOTE));
#endif

    settings_group_head(root, settings_d(D_LINK));
    lv_obj_t *c2 = settings_card(root);
    s_e_state = settings_value_row(c2, settings_d(D_VDB_STATE), "…");
    s_e_speed = settings_value_row(c2, settings_d(D_VDB_RATE), "…");

#if SETTINGS_USB
    if (settings_usb_supported()) {
        settings_usb_create(root);
    }
#endif

    s_e_addr_head = settings_group_head(root, settings_d(D_ADDRESS));
    lv_obj_t *c3 = settings_card(root);
    s_e_addr_card = c3;
    s_e_ip = settings_value_row(c3, settings_d(D_IPADDR), "…");
    s_e_mask = settings_value_row(c3, settings_d(D_NETMASK2), "…");
    s_e_gw = settings_value_row(c3, settings_d(D_ROUTER), "…");
    s_e_dns = settings_value_row(c3, settings_d(D_DNS), "…");

#if SETTINGS_USB
    settings_hint(c2, settings_usb_supported() ? settings_usb_eth_note() : settings_d(D_ETH_NOTE));
#else
    settings_hint(c2, settings_d(D_ETH_NOTE));
#endif

    eth_tick(NULL);
    s_eth_tick = lv_timer_create(eth_tick, TICK_MS, NULL);
    lv_obj_add_event_cb(root, eth_gone, LV_EVENT_DELETE, NULL);
    settings_mirror_start(c);
}
