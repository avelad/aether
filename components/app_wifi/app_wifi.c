/*
 * app_wifi — four views of one dataset (SCANNERS §10.2).
 *
 * AP list · channel overlap · signal over time · channel rating. They are four
 * because they are four genuinely different questions, not tabs beside
 * Bluetooth (§10).
 *
 * The band is READ, never asserted: "2.4 GHz only" is true of a C6 and false
 * of a C5, and a claim about the hardware that the app has no business
 * making. It shows the channels it was given and names the bands those fall in; a
 * co-processor that hears 5 GHz will simply produce 5 GHz channels.
 *
 * The channel graph and the time graph are the first screens in this OS that
 * genuinely prefer landscape — thirteen channels across an axis is cramped in
 * 540 px. They work in both, as APP-PATTERN §5 requires, and invite the turn.
 */
#include "app_wifi.h"

#include <stdio.h>
#include <string.h>

#include "lvgl.h"

#include "aether_font.h"
#include "aether_icons.h"
#include "os_chips.h"
#include "os_empty.h"
#include "os_core.h"
#include "os_metrics.h"
#include "os_palette.h"
#include "os_power.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_fmt.h"
#include "os_label.h"
#include "os_loading.h"
#include "os_signal.h"
#include "os_tabs.h"
#include "scan_metrics.h"
#include "svc_net.h"
#include "svc_scan.h"
#include "vendor_db.h"

/* ------------------------------------------------------------------ i18n */

#include "app_wifi_i18n_T.inc"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}
static const char *wifi_name(void)
{
    return T(T_NAME);
}

/* ----------------------------------------------------------------- state */

typedef enum {
    VIEW_LIST = 0,
    VIEW_CHAN,
    VIEW_TIME,
    VIEW_RATE,
    VIEW_COUNT
} view_t;

static lv_obj_t *s_root;
static lv_obj_t *s_body;
static lv_obj_t *s_count;
static lv_obj_t *s_band;
static lv_obj_t *s_tabs;
static lv_timer_t *s_tick;
static view_t s_view = VIEW_LIST;
static bool s_was_wide;
static uint32_t s_sorted_ms;

/* Which band the screen is about. Shared by the list, the graph and the
 * rating on purpose: they are three views of ONE dataset, and letting the
 * list say 5 GHz while the graph draws 2.4 would make the colour key between
 * them a lie. SCAN_BAND_UNKNOWN means "all", which is the only sensible
 * setting for a list and an impossible one for an axis. */
static scan_band_t s_pick = SCAN_BAND_UNKNOWN;

/* Which bands are actually on screen, as a bitmask of 1<<scan_band_t. */
static unsigned bands_present(void)
{
    const scan_net_table_t *t = svc_scan_networks();
    unsigned m = 0;
    for (size_t i = 0; i < t->n; i++) {
        m |= 1u << t->e[i].band;
    }
    return m & ~(1u << SCAN_BAND_UNKNOWN);
}

static int band_count(void)
{
    unsigned m = bands_present();
    int n = 0;
    while (m) {
        n += (int)(m & 1u);
        m >>= 1;
    }
    return n;
}

/* The band an axis should be drawn in: the chosen one, or the only one there
 * is. An axis cannot show "all" -- 2.4 GHz beside 5 GHz is 3% of the width. */
static scan_band_t axis_band(void)
{
    if (s_pick != SCAN_BAND_UNKNOWN) {
        return s_pick;
    }
    unsigned m = bands_present();
    for (int b = SCAN_BAND_2G4; b <= SCAN_BAND_6G; b++) {
        if (m & (1u << b)) {
            return (scan_band_t)b;
        }
    }
    return SCAN_BAND_2G4;
}

static bool row_in_band(const scan_net_t *w)
{
    return s_pick == SCAN_BAND_UNKNOWN || w->band == s_pick;
}

/* One colour per network, assigned by table position so a given AP keeps its
 * colour between the channel graph and the time graph. Without that the two
 * graphs cannot be read together. */
static const uint32_t SERIES[] = {
    0x4c8dff,
    0xe5484d,
    0x3fb950,
    0xf0b849,
    0x8ab4f8,
    0xc084fc,
    0x2dd4bf,
    0xfb923c,
};
static uint32_t series_color(size_t i)
{
    return SERIES[i % (sizeof SERIES / sizeof *SERIES)];
}

static void build_body(void);

/* ------------------------------------------------------------ formatting */

/* --------------------------------------------------------------- helpers */

static lv_obj_t *plain(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(o, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(o, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(o, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(o, false);
    return o;
}

static lv_obj_t *small_label(lv_obj_t *parent, const char *text, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, lv_color_hex(color), LV_PART_MAIN);
    return l;
}

/* The same label, pinned to the right of its column. lv_obj_set_style_flex_
 * cross_place(LV_FLEX_ALIGN_END) was supposed to do this and did not — the
 * numbers sat some 40 px short of the edge, left-aligned inside their own
 * column, in both scanner lists. Full width plus an explicit text-align does
 * not depend on the layout engine agreeing. */
static lv_obj_t *right_label(lv_obj_t *parent, const char *text, uint32_t color)
{
    lv_obj_t *l = small_label(parent, text, color);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    return l;
}

/* "2.4 GHz", "5 GHz", "6 GHz", or empty when the band is unknown. */
static void band_label(char *out, size_t cap, scan_band_t b)
{
    const double ghz = scan_band_ghz(b);
    if (ghz == 0) {
        out[0] = '\0';
        return;
    }
    char n[8];
    os_fmt_num(n, sizeof n, ghz, 0, 1);
    snprintf(out, cap, "%s GHz", n);
}

/* Which bands the networks on screen are actually in.
 *
 * Not a constant: a C6 hears one band and a C5 two, and the app cannot know
 * which co-processor it is talking to — nor should it need to. Channels 1-14 are 2.4 GHz; everything above is 5 GHz.
 * Empty when there is nothing to describe. */
static const char *band_str(void)
{
    static char out[24];
    char low[16];
    band_label(low, sizeof low, SCAN_BAND_2G4);
    const scan_net_table_t *t = svc_scan_networks();
    bool b24 = false, b5 = false;
    for (size_t i = 0; i < t->n; i++) {
        if (t->e[i].channel <= 14) {
            b24 = true;
        } else {
            b5 = true;
        }
    }
    if (b24 && b5) {
        snprintf(out, sizeof out, "%.*s · 5 GHz", (int)strcspn(low, " "), low);
    } else if (b5) {
        snprintf(out, sizeof out, "5 GHz");
    } else if (b24) {
        snprintf(out, sizeof out, "%s", low);
    } else {
        out[0] = '\0';
    }
    return out;
}

/* ------------------------------------------------------------ view: list */

/* The band picker. Only drawn when more than one band is on screen: with a
 * single band it would be a control with one useful setting, and the app looks
 * exactly as it did before 5 GHz ever arrived. */
static void band_pick_cb(lv_event_t *ev)
{
    s_pick = (scan_band_t)(intptr_t)lv_event_get_user_data(ev);
    os_haptic_click();
    build_body();
}

static void band_chips(lv_obj_t *parent)
{
    if (band_count() < 2) {
        return;
    }

    lv_obj_t *r = os_chips(parent);
    lv_obj_set_style_pad_hor(r, OS_MARGIN, LV_PART_MAIN);

    unsigned m = bands_present();
    /* "All" only where an axis is not being drawn. The graph and the rating
     * need one band; the list is happy with every one at once. */
    bool allow_all = (s_view == VIEW_LIST);

    for (int b = allow_all ? SCAN_BAND_UNKNOWN : SCAN_BAND_2G4; b <= SCAN_BAND_6G; b++) {
        if (b != SCAN_BAND_UNKNOWN && !(m & (1u << b))) {
            continue;
        }
        char label[16];
        band_label(label, sizeof label, (scan_band_t)b);
        const char *txt = (b == SCAN_BAND_UNKNOWN) ? T(T_BAND_ALL) : label;
        bool on = (b == SCAN_BAND_UNKNOWN) ? (s_pick == SCAN_BAND_UNKNOWN)
                                           : (axis_band() == b && s_pick != SCAN_BAND_UNKNOWN);
        if (!allow_all && b == axis_band()) {
            on = true;
        }

        lv_obj_set_flex_grow(os_chip(r, txt, on, OS_C_BLUE, band_pick_cb, (void *)(intptr_t)b), 1);
    }
}

/* Why there is nothing to show. A receiver that is searching, one that is busy
 * joining and one that is not there leave the same empty list. */
static void nothing(lv_obj_t *parent)
{
    net_join_t join;
    net_status_t net;
    svc_net_wifi_join_state(&join);
    if (join.state >= NET_JOIN_SWITCHING && join.state <= NET_JOIN_GETTING_IP) {
        os_loading_page(parent, T(T_JOINING), T(T_JOINING_WHY), OS_C_BLUE);
    } else if (svc_net_wifi_status(&net) && net.connected) {
        os_loading_page(parent, T(T_SEARCHING), T(T_SEARCHING_NET), OS_C_BLUE);
    } else if (svc_scan_source() == SCAN_SOURCE_NONE) {
        os_empty(parent, T(T_NO_RX), T(T_NO_RX_WHY));
    } else {
        os_loading_page(parent, T(T_SEARCHING), T(T_SEARCHING_WHY), OS_C_BLUE);
    }
}

static void view_list(lv_obj_t *parent)
{
    const scan_net_table_t *t = svc_scan_networks();
    band_chips(parent);

    for (size_t i = 0; i < t->n; i++) {
        const scan_net_t *w = &t->e[i];
        if (!row_in_band(w)) {
            continue;
        }

        lv_obj_t *row = plain(parent);
        lv_obj_set_width(row, LV_PCT(100));
        lv_obj_set_height(row, LV_SIZE_CONTENT);
        lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
        lv_obj_set_style_border_width(row, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(row, lv_color_hex(OS_C_SHEET), LV_PART_MAIN);
        lv_obj_set_style_pad_ver(row, 10, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(row, OS_MARGIN, LV_PART_MAIN);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(row, 12, LV_PART_MAIN);

        lv_obj_t *left = plain(row);
        lv_obj_set_height(left, LV_SIZE_CONTENT);
        lv_obj_set_flex_grow(left, 1);
        lv_obj_set_flex_flow(left, LV_FLEX_FLOW_COLUMN);

        lv_obj_t *ssid = lv_label_create(left);
        lv_label_set_text(ssid, w->hidden ? T(T_HIDDEN) : w->ssid);
        lv_obj_set_style_text_color(ssid, lv_color_hex(w->hidden ? OS_C_DIM : OS_C_WHITE), LV_PART_MAIN);
        os_label_scroll(ssid);
        lv_obj_set_width(ssid, LV_PCT(100));
        /* A colour swatch matching the graphs, so a row can be found in them. */
        lv_obj_set_style_border_side(ssid, LV_BORDER_SIDE_LEFT, LV_PART_MAIN);
        lv_obj_set_style_border_width(ssid, 3, LV_PART_MAIN);
        lv_obj_set_style_border_color(ssid, lv_color_hex(series_color(i)), LV_PART_MAIN);
        lv_obj_set_style_pad_left(ssid, 8, LV_PART_MAIN);

        char buf[128];
        char phy[24];
        char vendor[48];
        scan_phy_str(phy, sizeof phy, w->phy, w->sec);
        /* Who made the access point, from its BSSID's OUI. Absent when there is
         * no table on the card or the block is unlisted — in which case the row
         * simply says what it always said. */
        const char *v = vendor_db_oui(w->bssid, vendor, sizeof vendor);
        /* No separator when there is nothing to separate: most sources report
         * no PHY flags at all, which left every row ending in a bare "·". */
        int at = snprintf(buf, sizeof buf, "%s %d", T(T_CHANNEL), w->channel);
        /* The band beside the channel ONLY when there is more than one on
         * screen: channel 36 and channel 6 are not comparable numbers and the
         * list is where they sit together. With a single band the header
         * already names it. */
        char bl[16] = "";
        if (band_count() > 1) {
            band_label(bl, sizeof bl, (scan_band_t)w->band);
        }
        if (bl[0]) {
            at += snprintf(buf + at, sizeof buf - (size_t)at, " · %s", bl);
        }
        at += snprintf(buf + at, sizeof buf - (size_t)at, " · %s", scan_auth_name((scan_auth_t)w->auth));
        if (phy[0]) {
            at += snprintf(buf + at, sizeof buf - (size_t)at, " · %s", phy);
        }
        if (v) {
            snprintf(buf + at, sizeof buf - (size_t)at, " · %s", v);
        }
        lv_obj_t *meta = small_label(left, buf, OS_C_DIM);
        lv_obj_set_style_pad_top(meta, 3, LV_PART_MAIN);
        lv_obj_set_style_pad_left(meta, 11, LV_PART_MAIN);
        /* Truncate: adding the vendor made this line long enough to overflow —
         * "AVM Audiovisuelles Marketing und Computersysteme GmbH" is a real
         * company name, and the row is 401 px. Caught by --smoke on the same
         * change that caused it. */
        os_label_cut(meta);
        lv_obj_set_width(meta, LV_PCT(100));
        lv_obj_set_style_text_font(meta, &aether_font_20, LV_PART_MAIN);
        /* One line: the dots need a height to stop at. */
        lv_obj_set_height(meta, lv_font_get_line_height(&aether_font_20) + 3);

        /* An open network is the one thing a user must see at a glance. OWE is
         * deliberately not counted as open — no password, but every client
         * still gets an encrypted link. */
        if (scan_auth_is_open((scan_auth_t)w->auth)) {
            lv_obj_t *warn = small_label(left, T(T_OPEN_WARN), OS_C_WARN);
            lv_obj_set_style_pad_top(warn, 3, LV_PART_MAIN);
            lv_obj_set_style_pad_left(warn, 11, LV_PART_MAIN);
        }

        os_signal_set(os_signal_create(row), OS_SIGNAL_WIFI, w->rssi.value);
    }
}

/* ---------------------------------------------------- view: channel graph */

/* The overlapping-parabola view. Each AP is an arc as wide as the spectrum it
 * actually occupies, so an HT40 network visibly reaches a channel further than
 * a 20 MHz one — which is the interference nobody can explain without a
 * picture. */
static void draw_channels(lv_event_t *ev)
{
    lv_obj_t *cv = lv_event_get_target(ev);
    lv_layer_t *layer = lv_event_get_layer(ev);
    lv_area_t a;
    lv_obj_get_coords(cv, &a);

    const int32_t x0 = a.x1 + 34;
    const int32_t x1 = a.x2 - 8;
    const int32_t y0 = a.y1 + 18;
    const int32_t y1 = a.y2 - 26;
    const int32_t w = x1 - x0;
    const int32_t h = y1 - y0;
    if (w < 40 || h < 40) {
        return;
    }

    /* dBm -> y. -30 at the top, -95 at the baseline. */
    const int top = -30;
    const int bot = -95;
#define YOF(dbm) (y1 - (int32_t)(((float)((dbm) - bot) / (float)(top - bot)) * (float)h))
    /* channel -> x, over the domain of the band being drawn.
     *
     * 2.4 GHz runs from -1.5 to 15.5, not 0 to 14: a 22 MHz channel is 2.2
     * channels wide and a bonded block 4.4, so channel 1's lower skirt reaches
     * -1.2 and channel 13's upper one reaches 15.2. Mapping only 0..14 clipped
     * both of them flat against the axis.
     *
     * 5 GHz runs 32..177 in steps of 4, so the same skirt is a fifth of a
     * channel number rather than two — the arcs are narrow and separated, which
     * is what a band with non-overlapping 20 MHz channels actually looks like.
     *
     * One band at a time, and not by preference: 2.4 GHz beside 5 GHz on one
     * axis is 3% of the width, which is a chart nobody can read. */
    /* The axis is MEGAHERTZ, not channel numbers.
     *
     * Channel numbers looked like the natural unit and are not: they are 5 MHz
     * apart in both bands, so a 20 MHz channel is four of them on 5 GHz and one
     * on 2.4, and a 160 MHz block is thirty-two. Drawing in channel numbers
     * meant picking a different width per band and getting it wrong — every
     * 5 GHz network came out a quarter of its size. In MHz a width is a width,
     * and the numbers on the axis are the ones the router's settings page
     * shows. */
    const scan_band_t drawn = axis_band();
    const float dom_lo = (drawn == SCAN_BAND_5G) ? 5150.0f : 2400.0f;
    const float dom_hi = (drawn == SCAN_BAND_5G) ? 5850.0f : 2495.0f;
#define XOF(mhz) (x0 + (int32_t)((((float)(mhz) - dom_lo) / (dom_hi - dom_lo)) * (float)w))

    lv_draw_line_dsc_t grid;
    lv_draw_line_dsc_init(&grid);
    grid.color = lv_color_hex(OS_C_BTN);
    grid.width = 1;
    for (int d = -40; d >= -90; d -= 10) {
        grid.p1.x = (float)x0;
        grid.p1.y = (float)YOF(d);
        grid.p2.x = (float)x1;
        grid.p2.y = (float)YOF(d);
        lv_draw_line(layer, &grid);

        lv_draw_label_dsc_t lab;
        lv_draw_label_dsc_init(&lab);
        lab.text = NULL;
        static char tmp[8];
        snprintf(tmp, sizeof tmp, "%d", d);
        lab.text = tmp;
        lab.font = &aether_font_16;
        lab.color = lv_color_hex(OS_C_FAINT);
        lv_area_t la = {a.x1, YOF(d) - 10, a.x1 + 30, YOF(d) + 8};
        lv_draw_label(layer, &lab, &la);
    }

    /* baseline + channel ticks */
    grid.color = lv_color_hex(OS_C_FAINT);
    grid.width = 2;
    grid.p1.x = (float)x0;
    grid.p1.y = (float)y1;
    grid.p2.x = (float)x1;
    grid.p2.y = (float)y1;
    lv_draw_line(layer, &grid);

    /* Real channels only. Ticks stepping by 16 would print 68 and 84, which
     * are not channels anybody can be on: 5 GHz has a hole between 64 and 100
     * and the axis should show the hole, not label it. */
    static const uint8_t TICK_5G[] = {36, 44, 52, 60, 100, 108, 116, 124, 132, 140, 149, 157, 165};
    static const uint8_t TICK_24[] = {1, 3, 5, 7, 9, 11, 13};
    const uint8_t *ticks = (drawn == SCAN_BAND_5G) ? TICK_5G : TICK_24;
    const int nticks = (drawn == SCAN_BAND_5G) ? (int)(sizeof TICK_5G) : (int)(sizeof TICK_24);
    for (int ti = 0; ti < nticks; ti++) {
        const int ch = ticks[ti];
        lv_draw_label_dsc_t lab;
        lv_draw_label_dsc_init(&lab);
        static char tmp[16];
        snprintf(tmp, sizeof tmp, "%d", ch);
        lab.text = tmp;
        lab.font = &aether_font_16;
        lab.color = lv_color_hex(OS_C_DIM);
        lab.align = LV_TEXT_ALIGN_CENTER;
        /* +-20, not +-12: a 5 GHz channel is three digits and 24 px of box
         * turned 100 into "10". */
        const int32_t tx = XOF(scan_chan_freq_mhz((uint8_t)ch, drawn));
        lv_area_t la = {tx - 20, y1 + 4, tx + 20, y1 + 22};
        lv_draw_label(layer, &lab, &la);
    }

    const scan_net_table_t *t = svc_scan_networks();
    for (size_t i = 0; i < t->n; i++) {
        const scan_net_t *n = &t->e[i];
        if (n->band != drawn) {
            continue;
        }

        /* Centre and half-width in MHz, both from the record.
         *
         * A wide 5 GHz block is not centred on its primary — 802.11 fixes the
         * blocks, and a 160 MHz network whose primary is 100 occupies 100-128
         * and is centred on channel 114. Drawing it on 100 would put half the
         * emission on the wrong side of the axis.
         *
         * 2.4 GHz is different: 22 MHz of skirt, and `sec` shifts
         * the centre to whichever side the secondary half is on, because up
         * there the pair is not a fixed block. */
        int cf = scan_block_center_mhz(n->channel, (scan_band_t)n->band, n->width_mhz);
        if (!cf) {
            continue;
        }
        float centre = (float)cf;
        float half = (float)(n->width_mhz ? n->width_mhz : 20) / 2.0f;

        if (drawn == SCAN_BAND_2G4) {
            half = 11.0f;                       /* 22 MHz of occupied spectrum */
            if (n->sec == SCAN_SEC_ABOVE) {
                centre += 10.0f;
                half = 22.0f;
            } else if (n->sec == SCAN_SEC_BELOW) {
                centre -= 10.0f;
                half = 22.0f;
            }
        }

        int32_t peak_y = YOF((int)n->rssi.value);
        if (peak_y < y0) {
            peak_y = y0;
        }
        if (peak_y > y1) {
            peak_y = y1;
        }

        lv_draw_line_dsc_t arc;
        lv_draw_line_dsc_init(&arc);
        arc.color = lv_color_hex(series_color(i));
        arc.width = 2;
        arc.round_start = arc.round_end = 1;

        /* A parabola sampled in segments: LVGL has no filled-curve primitive
         * and a polyline of a dozen points is indistinguishable at this size. */
        const int SEG = 16;
        float prev_x = 0;
        float prev_y = 0;
        for (int s = 0; s <= SEG; s++) {
            float f = (float)s / (float)SEG;               /* 0..1 */
            float off = (f * 2.0f - 1.0f);                 /* -1..1 */
            float chf = centre + off * half;   /* MHz */
            float k = 1.0f - off * off;                    /* parabola */
            float px = (float)XOF(chf);
            float py = (float)y1 - k * (float)(y1 - peak_y);
            if (s > 0) {
                arc.p1.x = prev_x;
                arc.p1.y = prev_y;
                arc.p2.x = px;
                arc.p2.y = py;
                lv_draw_line(layer, &arc);
            }
            prev_x = px;
            prev_y = py;
        }

        if (!n->hidden && n->ssid[0]) {
            lv_draw_label_dsc_t lab;
            lv_draw_label_dsc_init(&lab);
            lab.text = n->ssid;
            lab.font = &aether_font_16;
            lab.color = lv_color_hex(series_color(i));
            lab.align = LV_TEXT_ALIGN_CENTER;
            /* Stagger by series so a stack of routers on one channel does not
             * print every name on top of the others. Real air does this; the
             * tidy synthetic room never did. */
            int32_t lift = 20 + (int32_t)(i % 3) * 17;
            lv_area_t la = {XOF(centre) - 70, peak_y - lift, XOF(centre) + 70, peak_y - lift + 18};
            lv_draw_label(layer, &lab, &la);
        }
    }
#undef YOF
#undef XOF
}

static void view_channels(lv_obj_t *parent)
{
    band_chips(parent);
    bool wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);

    lv_obj_t *cv = plain(parent);
    lv_obj_set_width(cv, LV_PCT(100));
    lv_obj_set_height(cv, wide ? 300 : 380);
    lv_obj_add_event_cb(cv, draw_channels, LV_EVENT_DRAW_MAIN, NULL);
}

/* ------------------------------------------------------- view: time graph */

static void draw_time(lv_event_t *ev)
{
    lv_obj_t *cv = lv_event_get_target(ev);
    lv_layer_t *layer = lv_event_get_layer(ev);
    lv_area_t a;
    lv_obj_get_coords(cv, &a);

    const int32_t x0 = a.x1 + 34;
    const int32_t x1 = a.x2 - 8;
    const int32_t y0 = a.y1 + 10;
    const int32_t y1 = a.y2 - 22;
    const int32_t w = x1 - x0;
    const int32_t h = y1 - y0;
    if (w < 40 || h < 40) {
        return;
    }

    const int top = -30;
    const int bot = -95;
#define YOF(dbm) (y1 - (int32_t)(((float)((dbm) - bot) / (float)(top - bot)) * (float)h))

    lv_draw_line_dsc_t grid;
    lv_draw_line_dsc_init(&grid);
    grid.color = lv_color_hex(OS_C_BTN);
    grid.width = 1;
    for (int d = -40; d >= -90; d -= 10) {
        grid.p1.x = (float)x0;
        grid.p1.y = (float)YOF(d);
        grid.p2.x = (float)x1;
        grid.p2.y = (float)YOF(d);
        lv_draw_line(layer, &grid);

        lv_draw_label_dsc_t lab;
        lv_draw_label_dsc_init(&lab);
        static char tmp[8];
        snprintf(tmp, sizeof tmp, "%d", d);
        lab.text = tmp;
        lab.font = &aether_font_16;
        lab.color = lv_color_hex(OS_C_FAINT);
        lv_area_t la = {a.x1, YOF(d) - 10, a.x1 + 30, YOF(d) + 8};
        lv_draw_label(layer, &lab, &la);
    }

    const scan_net_table_t *t = svc_scan_networks();
    int8_t hist[SCAN_HIST_LEN];
    for (size_t i = 0; i < t->n; i++) {
        size_t n = scan_net_history(&t->e[i], hist, SCAN_HIST_LEN);
        if (n < 2) {
            continue;
        }

        lv_draw_line_dsc_t line;
        lv_draw_line_dsc_init(&line);
        line.color = lv_color_hex(series_color(i));
        line.width = 2;
        line.round_start = line.round_end = 1;

        for (size_t s = 1; s < n; s++) {
            line.p1.x = (float)(x0 + (int32_t)((float)(s - 1) / (float)(n - 1) * (float)w));
            line.p1.y = (float)YOF(hist[s - 1]);
            line.p2.x = (float)(x0 + (int32_t)((float)s / (float)(n - 1) * (float)w));
            line.p2.y = (float)YOF(hist[s]);
            lv_draw_line(layer, &line);
        }
    }
#undef YOF
}

static void view_time(lv_obj_t *parent)
{
    bool wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);

    lv_obj_t *cv = plain(parent);
    lv_obj_set_width(cv, LV_PCT(100));
    lv_obj_set_height(cv, wide ? 280 : 340);
    lv_obj_add_event_cb(cv, draw_time, LV_EVENT_DRAW_MAIN, NULL);

    lv_obj_t *axis = plain(parent);
    lv_obj_set_width(axis, LV_PCT(100));
    lv_obj_set_height(axis, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(axis, OS_MARGIN, LV_PART_MAIN);
    lv_obj_set_flex_flow(axis, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(axis, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    small_label(axis, T(T_WINDOW), OS_C_FAINT);
    small_label(axis, T(T_NOW), OS_C_FAINT);

    /* The legend is what makes two graphs one dataset: same colour, same AP. */
    const scan_net_table_t *t = svc_scan_networks();
    lv_obj_t *legend = plain(parent);
    lv_obj_set_width(legend, LV_PCT(100));
    lv_obj_set_height(legend, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(legend, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(legend, LV_FLEX_FLOW_ROW_WRAP);
    for (size_t i = 0; i < t->n; i++) {
        lv_obj_t *chip = small_label(legend, t->e[i].hidden ? T(T_HIDDEN) : t->e[i].ssid, series_color(i));
        lv_obj_set_style_pad_hor(chip, 6, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(chip, 3, LV_PART_MAIN);
    }
}

/* ------------------------------------------------------- view: rating */

/* The three 5 GHz channels with the fewest networks on them. */
static size_t rank_5g(const scan_net_table_t *t, int rank[3])
{
    int used[256] = {0};
    for (size_t i = 0; i < t->n; i++) {
        if (t->e[i].band == SCAN_BAND_5G) {
            used[t->e[i].channel]++;
        }
    }
    int best[3] = {0, 0, 0};
    for (int c = 36; c <= 165; c += 4) {
        for (int k = 0; k < 3; k++) {
            if (best[k] && used[c] >= used[best[k]]) {
                continue;
            }
            for (int j = 2; j > k; j--) {
                best[j] = best[j - 1];
            }
            best[k] = c;
            break;
        }
    }
    rank[0] = best[0];
    rank[1] = best[1];
    rank[2] = best[2];
    return (size_t)((best[0] ? 1 : 0) + (best[1] ? 1 : 0) + (best[2] ? 1 : 0));
}

/* One ranked channel: its number, its load relative to this scan, its noise and how many sit on it. */
static void rating_row(lv_obj_t *parent, const scan_ap_t *aps, size_t n, int ch, float lo, float span)
{
    char buf[96];
    float noise = scan_channel_noise_dbm(aps, n, ch);

    int pct = (int)(((noise - lo) / span) * 94.0f) + 6;
    if (pct < 6) {
        pct = 6;
    }
    if (pct > 100) {
        pct = 100;
    }

    uint32_t col;
    if (pct < 30) {
        col = OS_C_GOOD;
    } else if (pct < 55) {
        col = 0x8bc34a;
    } else if (pct < 80) {
        col = OS_C_WARN;
    } else {
        col = OS_C_BAD;
    }

    lv_obj_t *row = plain(parent);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(row, OS_MARGIN, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(row, 7, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    snprintf(buf, sizeof buf, "%2d", ch);
    lv_obj_t *cl = small_label(row, buf, OS_C_WHITE);
    lv_obj_set_width(cl, 34);

    lv_obj_t *track = lv_obj_create(row);
    lv_obj_set_height(track, 14);
    lv_obj_set_flex_grow(track, 1);
    lv_obj_set_style_bg_color(track, lv_color_hex(OS_C_BTN), LV_PART_MAIN);
    lv_obj_set_style_border_width(track, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(track, 4, LV_PART_MAIN);
    lv_obj_set_style_pad_all(track, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(track, false);

    lv_obj_t *fill = lv_obj_create(track);
    lv_obj_set_size(fill, LV_PCT(pct), LV_PCT(100));
    lv_obj_align(fill, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_style_bg_color(fill, lv_color_hex(col), LV_PART_MAIN);
    lv_obj_set_style_border_width(fill, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(fill, 4, LV_PART_MAIN);
    lv_obj_set_scrollable(fill, false);

    /* How many APs actually sit on this channel, which is the number a
     * plain counter would have shown — and which is deliberately NOT what
     * the bar is measuring. */
    int here = 0;
    for (size_t i = 0; i < n; i++) {
        if (aps[i].channel == ch) {
            here++;
        }
    }
    snprintf(buf, sizeof buf, "%d dBm · %d", (int)(noise - 0.5f), here);
    lv_obj_t *cnt = right_label(row, buf, OS_C_FAINT);
    lv_obj_set_width(cnt, 104);
    lv_obj_set_style_pad_left(cnt, 8, LV_PART_MAIN);
}

static void view_rating(lv_obj_t *parent)
{
    const scan_net_table_t *t = svc_scan_networks();
    band_chips(parent);
    const scan_band_t drawn = axis_band();

    /* scan_metrics wants only what the crowding maths needs, and only from the
     * band being rated: a 5 GHz network is not competition for channel 6. */
    scan_ap_t aps[SCAN_NET_MAX];
    size_t n = 0;
    for (size_t i = 0; i < t->n && n < SCAN_NET_MAX; i++) {
        if (t->e[i].band != drawn) {
            continue;
        }
        aps[n].channel = (int8_t)t->e[i].channel;
        aps[n].rssi = (int8_t)t->e[i].rssi.value;
        aps[n].sec = t->e[i].sec;
        n++;
    }

    char buf[96];
    int rank[13];
    size_t ranked = 0;

    if (drawn == SCAN_BAND_5G) {
        /* Occupancy, not overlap. On 2.4 GHz the score is about channels
         * bleeding into their neighbours, which is that band's whole problem.
         * On 5 GHz the 20 MHz channels do not overlap at all, and the one thing
         * that WOULD overlap -- an 80 or 160 MHz block -- is not in the record,
         * because `sec` can only say HT40. So this counts who is sitting where
         * and says that is what it is doing. Scoring overlap we cannot see
         * would be a number with nothing behind it. */
        /* Counted off the TABLE, not off `aps`: scan_ap_t.channel is int8_t,
         * which cannot hold 165 — it arrives as -91. scan_metrics is a 2.4 GHz
         * crowding model and its record is sized for that band, so 5 GHz reads
         * the numbers where they are still whole. The compiler caught this one
         * before any pixel did. */
        ranked = rank_5g(t, rank);
    } else {
        /* Europe: channels 12 and 13 are legal here. A regulatory question the
         * app answers, not scan_metrics. */
        ranked = scan_channel_rank(aps, n, true, rank, 13);
    }

    snprintf(buf, sizeof buf, "%s: %d, %d, %d", T(T_BEST), ranked > 0 ? rank[0] : 0, ranked > 1 ? rank[1] : 0,
        ranked > 2 ? rank[2] : 0);
    lv_obj_t *best = lv_obj_create(parent);
    lv_obj_set_width(best, LV_PCT(100));
    lv_obj_set_height(best, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(best, lv_color_hex(OS_C_GOOD_DIM), LV_PART_MAIN);
    lv_obj_set_style_border_width(best, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(best, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_all(best, 12, LV_PART_MAIN);
    lv_obj_set_scrollable(best, false);
    small_label(best, buf, OS_C_GOOD);

    /* Header row. */
    lv_obj_t *hdr = plain(parent);
    lv_obj_set_width(hdr, LV_PCT(100));
    lv_obj_set_height(hdr, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(hdr, OS_MARGIN, LV_PART_MAIN);
    lv_obj_set_style_pad_top(hdr, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(hdr, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    small_label(hdr, T(T_CHANNEL), OS_C_DIM);
    small_label(hdr, T(T_LOAD), OS_C_DIM);

    /* The bar is RELATIVE to this scan, not absolute dBm — and that is not a
     * cosmetic choice. One loud HT40 access point raises the floor across nine
     * channels at once, so on an absolute scale every channel in a normal flat
     * lands between 78 % and 88 % and the bar says nothing at all. Normalising
     * between the quietest and busiest channel present is what makes the
     * difference legible. The dBm is printed beside it so the absolute level is
     * not lost. */
    float lo = 0.0f;
    float hi = -200.0f;
    for (size_t r = 0; r < ranked; r++) {
        float d = scan_channel_noise_dbm(aps, n, rank[r]);
        if (r == 0 || d < lo) {
            lo = d;
        }
        if (d > hi) {
            hi = d;
        }
    }
    float span = hi - lo;
    if (span < 1.0f) {
        span = 1.0f;      /* every channel equal: all bars minimal */
    }

    for (size_t r = 0; r < ranked; r++) {
        rating_row(parent, aps, n, rank[r], lo, span);
    }
}

/* ----------------------------------------------------------------- tabs */

static void tab_clicked(lv_event_t *ev)
{
    view_t v = (view_t)(intptr_t)lv_event_get_user_data(ev);
    if (v == s_view) {
        return;
    }
    s_view = v;
    os_haptic_tick();
    build_body();
}

static void build_body(void)
{
    if (!s_body) {
        return;
    }
    /* The AP list is long enough to scroll and is rebuilt on every tick, so
     * without this the view snapped back to the top every two seconds — the
     * same complaint app_ble's list earned. The graphs redraw from a canvas
     * callback and are unaffected. */
    int32_t keep = lv_obj_get_scroll_y(s_body);
    lv_obj_clean(s_body);
    os_tabs_set(s_tabs, (int)s_view);
    if (svc_scan_networks()->n == 0) {
        nothing(s_body);
        return;
    }

    switch (s_view) {
    case VIEW_CHAN:
        view_channels(s_body);
        break;
    case VIEW_TIME:
        view_time(s_body);
        break;
    case VIEW_RATE:
        view_rating(s_body);
        break;
    case VIEW_LIST:
    default:
        view_list(s_body);
        break;
    }
    if (keep > 0) {
        lv_obj_update_layout(s_body);
        lv_obj_scroll_to_y(s_body, keep, LV_ANIM_OFF);
    }
}

/* Sorted by signal, an unthrottled list reshuffles on every tick as RSSI
 * wanders a decibel -- and because this view is rebuilt rather than reconciled,
 * a reshuffle moves the text under the finger. app_ble settled on the same
 * number for the same reason. */
#define REORDER_EVERY_MS 5000

static void refresh(void)
{
    svc_scan_poll(lv_tick_get());
    /* On a network the receiver no longer listens by itself: each survey has
     * to be asked for (svc_net.h), and somebody is looking at this list. */
    svc_net_wifi_scan();

    /* THE LIST STOPS BEING REWRITTEN WHILE A FINGER IS ON IT.
     *
     * Every tick destroys this view and builds it again -- twenty networks is
     * some hundred and sixty objects -- so a rebuild landing mid-gesture is a
     * stutter under the finger. It was invisible while the survey found nothing
     * and arrived with the co-processor's first real results.
     *
     * Nothing is lost by waiting: svc_scan_poll() above still runs, so
     * sightings are still folded in and aged, and the view is brought up to
     * date the moment the list comes to rest. */
    if (s_body && lv_obj_is_scrolling(s_body)) {
        return;
    }

    const uint32_t now = lv_tick_get();
    if (!s_sorted_ms || (uint32_t)(now - s_sorted_ms) >= REORDER_EVERY_MS) {
        svc_scan_sort_networks(SCAN_SORT_SIGNAL);
        s_sorted_ms = now ? now : 1;
    }
    if (s_count) {
        char buf[48];
        /* What is on SCREEN, not what is in the table: with the list filtered
         * to 5 GHz, "12 networks" above two rows is a lie about the filter. */
        const scan_net_table_t *nt = svc_scan_networks();
        int shown = 0;
        for (size_t i = 0; i < nt->n; i++) {
            if (s_view == VIEW_LIST ? row_in_band(&nt->e[i]) : nt->e[i].band == axis_band()) {
                shown++;
            }
        }
        snprintf(buf, sizeof buf, T(T_COUNT_FMT), shown);
        lv_label_set_text(s_count, buf);
    }
    if (s_band) {
        lv_label_set_text(s_band, band_str());
    }
    build_body();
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

    s_tabs = os_tabs(root, OS_C_LINK);
    static const int TAB_STR[VIEW_COUNT] = {T_TAB_LIST, T_TAB_CHAN, T_TAB_TIME, T_TAB_RATE};
    for (int i = 0; i < VIEW_COUNT; i++) {
        os_tab(s_tabs, T(TAB_STR[i]), i == (int)s_view, tab_clicked, (void *)(intptr_t)i);
    }

    lv_obj_t *sub = plain(root);
    lv_obj_set_width(sub, LV_PCT(100));
    lv_obj_set_height(sub, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(sub, lv_color_hex(OS_C_CARD), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(sub, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(sub, 7, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(sub, OS_MARGIN, LV_PART_MAIN);
    lv_obj_set_flex_flow(sub, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(sub, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_count = small_label(sub, "", OS_C_DIM);
    /* The band is stated, not implied — and so is what was left out of it. */
    s_band = small_label(sub, band_str(), OS_C_DIM);

    s_body = lv_obj_create(root);
    lv_obj_set_width(s_body, LV_PCT(100));
    lv_obj_set_flex_grow(s_body, 1);
    lv_obj_set_style_bg_opa(s_body, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_body, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_body, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_body, 0, LV_PART_MAIN);
    os_corner_list_end(s_body, 0);
    lv_obj_set_style_pad_row(s_body, 8, LV_PART_MAIN);
    lv_obj_set_scroll_dir(s_body, LV_DIR_VER);
    lv_obj_set_flex_flow(s_body, LV_FLEX_FLOW_COLUMN);

    /* refresh(), not build_body(): the tables are empty until something polls
     * them, so building straight away opened the app on "nothing on the air"
     * and left it there until the two-second timer came round. */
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
    lv_obj_clean(s_root);
    s_body = NULL;
    s_count = NULL;
    s_band = NULL;
    s_tabs = NULL;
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
    s_view = VIEW_LIST;
    s_pick = SCAN_BAND_UNKNOWN;
    /* Zeroed so the first refresh sorts: opening on arrival order, with the
     * strongest network somewhere in the middle, is what the throttle would
     * otherwise buy for its first five seconds. */
    s_sorted_ms = 0;
    s_was_wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    build_face(root);
    lv_obj_add_event_cb(root, on_resize, LV_EVENT_SIZE_CHANGED, NULL);

    if (s_tick) {
        lv_timer_delete(s_tick);
    }
    /* Two seconds: the graphs are the point, and redrawing thirteen parabolas
     * every second buys nothing a scan sweep can actually deliver. */
    s_tick = lv_timer_create(tick_cb, 2000, NULL);
}

static void on_destroy(void)
{
    os_power_wake_unlock();
    if (s_tick) {
        lv_timer_delete(s_tick);
        s_tick = NULL;
    }
    s_root = NULL;
    s_body = NULL;
    s_count = NULL;
    s_band = NULL;
    s_tabs = NULL;
}

static void on_resume(void)
{
    refresh();
}

static const os_app_t WIFI_APP = {
    .id = "wifi",
    .name = wifi_name,
    .icon = AETHER_SYM_WIFI,
    .color = 0x30d158,
    /* Either C6 mode lists networks: promiscuous capture in sniffer mode,
     * a station scan in hosted mode. */
    .needs_radio = OS_RADIO_RID | OS_RADIO_WIFI,
    .on_create = on_create,
    .on_destroy = on_destroy,
    .on_resume = on_resume,
};

void app_wifi_register(void)
{
    os_app_register(&WIFI_APP);
}
