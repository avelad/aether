/*
 * Meshtastic — the conversations and the nodes.
 *
 * The model underneath is done and tested: mesh_msgs holds the history and its
 * acknowledgements, mesh_nodedb holds who is out there. This file is the part
 * that has to be looked at rather than asserted, so it stays thin — every
 * question it answers ("how many hops", "was this delivered") is answered by a
 * function that already has a test.
 *
 * NEEDS THE CARD. Messages and the node list live on the microSD (§7), so the
 * descriptor sets .needs_sd and the OS does the rest: the tile dims, the app
 * refuses to open, and a tap explains why. There is deliberately no in-app
 * "insert a card" screen — that would be a second answer to a question the OS
 * already answers, and the two would drift.
 */
#include "app_meshtastic.h"
#include "os_swipe.h"

#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "aether_font.h"
#include "aether_icons.h"
#include "mesh_config.h"
#include "mesh_hw_model.h"
#include "mesh_presets.h"
#include "mesh_msgs.h"
#include "mesh_profiles.h"
#include "app_maps.h"
#include "mesh_nodedb.h"
#include "mesh_position.h"
#include "mesh_security.h"
#include "mesh_utf8.h"
#include "mesh_waypoints.h"
#include "emoji.h"
#include "aether_emoji.h"
#include "svc_gnss.h"
#include "os_core.h"
#include "os_i18n.h"
#include "os_list.h"
#include "os_notify.h"
#include "os_power.h"
#include "os_ring.h"
#include "esp_timer.h"
#include <time.h>

#include "os_input.h"
#include "os_modal.h"
#include "os_ui.h"
#include "os_lock.h"
#include "os_clipboard.h"
#include "os_codeview.h"
#include "os_codeinfo.h"
#include "esp_random.h"
#include "mesh_crypto.h"
#include "mesh_url.h"
#include "app_settings.h"
#include "svc_mesh.h"
#include "mesh_paging.h"
#include "os_time.h"

#include "app_meshtastic_i18n_M.inc"
#include "heart_icons.h"
#include "esp_attr.h"

/* Missing translation falls back to English, never to a null. */
static const char *M(int id)
{
    const char *s = M_STR[os_i18n_lang()][id];
    return s ? s : M_STR[OS_LANG_EN][id];
}

#include "mesh_beacon.h"
#include "app_meshtastic_i18n_B.inc"
static const char *B(int id)
{
    const char *s = B_STR[os_i18n_lang()][id];
    return s ? s : B_STR[OS_LANG_EN][id];
}

#include "app_meshtastic_i18n_J.inc"
static const char *J(int id)
{
    const char *s = J_STR[os_i18n_lang()][id];
    return s ? s : J_STR[OS_LANG_EN][id];
}

#include "app_meshtastic_i18n_N.inc"

static const char *N(int id)
{
    const char *s = N_STR[os_i18n_lang()][id];
    return s ? s : N_STR[OS_LANG_EN][id];
}

#include "app_meshtastic_i18n_G.inc"
static const char *G(int id)
{
    const char *s = G_STR[os_i18n_lang()][id];
    return s ? s : G_STR[OS_LANG_EN][id];
}

/* The wall clock, in seconds. os_time has no "now" of its own -- it formats
 * timestamps rather than producing them -- so this is time(), which os_time_init
 * has already pointed at the RTC. Zero until something has synced, and every
 * caller here treats zero as "do not judge age". */
static uint32_t now_s(void)
{
    return (uint32_t)time(NULL);
}

EXT_RAM_BSS_ATTR static mesh_config_t s_cfg;
static lv_obj_t *s_list;

/* A CHANNEL CONVERSATION FROM ANOTHER RADIO PROFILE.
 *
 * Switching profile puts the outgoing channels away (mesh_profiles.h); their
 * conversations are kept, read-only, under the profile they belong to. The
 * channel a conversation names is on the live configuration or in that kept
 * set -- never the live slot of the same number, which is somebody else. */
static bool conv_elsewhere(const mesh_conv_t *c)
{
    return c != NULL && !mesh_conv_active(c);
}

static const mesh_channel_t *conv_chan(const mesh_conv_t *c)
{
    if (c == NULL || c->dm || c->channel >= MESH_CHANNEL_SLOTS) {
        return NULL;
    }
    if (!conv_elsewhere(c)) {
        return &s_cfg.channels[c->channel];
    }
    const mesh_config_t *p = mesh_profiles_find(c->profile);
    return p ? &p->channels[c->channel] : NULL;
}

/* Only the profile's name, for a sentence: "LongFast", "SFNarrow". */
static bool profile_name(uint32_t id, char *out, size_t cap)
{
    const mesh_config_t *p = id == mesh_config_profile_id(&s_cfg) ? &s_cfg : mesh_profiles_find(id);
    if (p == NULL) {
        if (cap) {
            out[0] = '\0';
        }
        return false;
    }
    snprintf(out, cap, "%s",
        (!p->community_profile[0] && !p->use_preset) ? "Custom" : mesh_config_display_name(p));
    return true;
}

/* -------------------------------------------------------- waypoints: shared -- */

static void wp_open(uint32_t id);            /* pushes the detail view */
#define SHARE_CHATS_MAX 12
static int direct_chats(uint32_t *nodes, uint32_t *last_s, int cap);
static void wp_show_map(uint32_t id);

/* The pin's glyph: what the sender chose when this device can draw it, the
 * pushpin when it cannot. A codepoint outside our emoji set would be a box. */
static uint32_t wp_glyph(uint32_t icon)
{
    const uint32_t cp = icon ? icon : 0x1F4CD;
    return emoji_image(cp, false) ? cp : 0x1F4CD;
}

/* The emoji as a picture, scaled: the set carries 18 and 28 px, and a list row
 * or a detail heading wants something nearer 40. */
static lv_obj_t *wp_icon_image(lv_obj_t *parent, uint32_t icon, int32_t px)
{
    lv_obj_t *img = lv_image_create(parent);
    lv_image_set_src(img, emoji_image(wp_glyph(icon), true));
    lv_image_set_scale(img, (uint32_t)(256 * px / 28));
    lv_obj_set_scrollable(img, false);
    lv_obj_set_clickable(img, false);
    return img;
}

/* The pin's glyph in a fixed square, centred: the emoji is scaled, and a bare
 * scaled image sits against the edge of whatever holds it. */
static lv_obj_t *icon_slot(lv_obj_t *parent, uint32_t icon, int32_t box, int32_t px)
{
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_remove_style_all(c);
    lv_obj_set_size(c, box, box);
    lv_obj_set_scrollable(c, false);
    lv_obj_set_clickable(c, false);
    lv_obj_t *img = wp_icon_image(c, icon, px);
    lv_obj_center(img);
    return c;
}

static uint32_t utf8_first(const char *s)
{
    const unsigned char *u = (const unsigned char *)s;
    if (u[0] < 0x80) {
        return u[0];
    }
    if ((u[0] & 0xE0) == 0xC0) {
        return ((u[0] & 0x1Fu) << 6) | (u[1] & 0x3Fu);
    }
    if ((u[0] & 0xF0) == 0xE0) {
        return ((u[0] & 0x0Fu) << 12) | ((u[1] & 0x3Fu) << 6) | (u[2] & 0x3Fu);
    }
    return ((u[0] & 0x07u) << 18) | ((u[1] & 0x3Fu) << 12) | ((u[2] & 0x3Fu) << 6) | (u[3] & 0x3Fu);
}

/* Who, by node number: "You" for ourselves, the name when we have one, the
 * !id when we do not. */
static const char *node_label(uint32_t num, char *buf, size_t cap)
{
    if (num == 0) {
        snprintf(buf, cap, "%s", M(M_YOU));
        return buf;
    }
    const mesh_node_t *n = mesh_nodedb_find(num);
    char nm[48];
    if (n && (n->long_name[0] || n->short_name[0])) {
        snprintf(buf, cap, "%s", mesh_nodedb_name(n, nm, sizeof nm));
    } else {
        snprintf(buf, cap, "!%08x", (unsigned)num);
    }
    return buf;
}

static void chan_name(uint8_t ch, char *out, size_t cap)
{
    const char *nm = ch < MESH_CHANNEL_SLOTS ? mesh_channel_effective_name(&s_cfg.channels[ch]) : "";
    snprintf(out, cap, "#%s", nm[0] ? nm : "?");
}

static const char *wp_state_text(mesh_wp_tx_t st)
{
    switch (st) {
    case MESH_WP_TX_QUEUED:
        return M(M_WP_ST_QUEUED);
    /* A neighbour repeating it is tracked (and tested) but is not a status the
     * screens announce: it reads as sent, which it is. */
    case MESH_WP_TX_SENT:
    case MESH_WP_TX_REPEATED:
        return M(M_WP_ST_SENT);
    case MESH_WP_TX_FAILED:
        return M(M_WP_ST_FAILED);
    default:
        return "";
    }
}

static uint32_t wp_state_colour(mesh_wp_tx_t st)
{
    switch (st) {
    case MESH_WP_TX_REPEATED:
        return 0x3fb950;
    case MESH_WP_TX_FAILED:
        return 0xf0b429;
    default:
        return 0x8a949e;
    }
}

/* Distance alone, for a list column; the bearing is the detail's business. */
static bool wp_dist_text(const mesh_wp_t *w, char *out, size_t cap)
{
    int32_t lat;
    int32_t lon;
    if (!svc_mesh_own_position(&lat, &lon)) {
        if (cap) {
            out[0] = '\0';
        }
        return false;
    }
    svc_mesh_fmt_distance(out, cap, mesh_position_distance_m(lat, lon, w->lat, w->lon));
    return true;
}

static const char *wp_tx_error(svc_mesh_tx_t r)
{
    switch (r) {
    case SVC_MESH_TX_NO_RADIO:
        return M(M_TX_NORADIO);
    case SVC_MESH_TX_DUTY_SPENT:
        return M(M_TX_DUTY);
    case SVC_MESH_TX_NO_CHANNEL:
        return M(M_TX_NOCHANNEL);
    case SVC_MESH_TX_UNMESSAGEABLE:
        return M(M_DM_UNMESSAGEABLE);
    case SVC_MESH_TX_NOT_ALLOWED:
        return M(M_WP_ERR_LOCKED);
    case SVC_MESH_TX_NO_POSITION:
        return M(M_WP_ERR_NOPOS);
    case SVC_MESH_TX_TOO_LONG:
        return M(M_WP_ERR_NAME);
    default:
        return M(M_TX_BUSY);
    }
}

/* ------------------------------------------------- text that must not go stale -- */

/* "Expires in 43 min", "2 h ago" and a distance were worked out when a view was
 * BUILT and then sat there: a list left open said 43 minutes for an hour. The
 * views that show one register the label here, tagged with the pin and with what
 * it says, and a slow tick re-derives the text in place -- never rebuilding the
 * view, which would throw away a scroll position or a keyboard. A label that is
 * deleted removes itself. Something that is no longer active is reported instead
 * of edited, because the right answer there is for the view to redraw. */
typedef enum {
    DYN_EXPIRY,
    DYN_DIST,
    DYN_REL,
    DYN_META,
    DYN_SUB
} dyn_kind_t;
enum {
    VIEW_LIST = 0,
    VIEW_THREAD = 1,
    VIEW_DETAIL = 2
};
#define DYN_MAX 160
static struct {
    lv_obj_t *label;
    uint32_t id;
    uint8_t kind, view;
} s_dyn[DYN_MAX];
static int s_dyn_n;

static void dyn_gone_cb(lv_event_t *e)
{
    lv_obj_t *t = lv_event_get_target(e);
    for (int i = 0; i < s_dyn_n; i++) {
        if (s_dyn[i].label == t) {
            s_dyn[i].label = NULL;
        }
    }
}

static void dyn_compact(void)
{
    int k = 0;
    for (int i = 0; i < s_dyn_n; i++) {
        if (s_dyn[i].label) {
            s_dyn[k++] = s_dyn[i];
        }
    }
    s_dyn_n = k;
}

/* A view is being rebuilt: forget what it had registered. */
static void dyn_reset(int view)
{
    for (int i = 0; i < s_dyn_n; i++) {
        if (s_dyn[i].view == view) {
            s_dyn[i].label = NULL;
        }
    }
    dyn_compact();
}

static void dyn_add(lv_obj_t *label, uint32_t id, dyn_kind_t kind, int view)
{
    if (!label) {
        return;
    }
    if (s_dyn_n >= DYN_MAX) {
        dyn_compact();
    }
    if (s_dyn_n >= DYN_MAX) {
        return;
    }
    s_dyn[s_dyn_n].label = label;
    s_dyn[s_dyn_n].id = id;
    s_dyn[s_dyn_n].kind = (uint8_t)kind;
    s_dyn[s_dyn_n].view = (uint8_t)view;
    s_dyn_n++;
    lv_obj_add_event_cb(label, dyn_gone_cb, LV_EVENT_DELETE, NULL);
}

static void dyn_format(const mesh_wp_t *w, dyn_kind_t kind, char *out, size_t cap)
{
    const uint32_t now = now_s();
    char a[80];
    char b[80];
    char who[64];
    char ch[48];
    char age[40];
    switch (kind) {
    case DYN_EXPIRY:
        svc_mesh_fmt_expiry(out, cap, w->expire_s, now);
        break;
    case DYN_DIST:
        if (!wp_dist_text(w, out, cap) && cap) {
            out[0] = '\0';
        }
        break;
    case DYN_REL:
        if (!svc_mesh_fmt_relative(out, cap, w->lat, w->lon) && cap) {
            out[0] = '\0';
        }
        break;
    case DYN_META:
        svc_mesh_fmt_expiry(b, sizeof b, w->expire_s, now);
        if (svc_mesh_fmt_relative(a, sizeof a, w->lat, w->lon)) {
            snprintf(out, cap, "%s \xC2\xB7 %s", a, b);
        } else {
            snprintf(out, cap, "%s", b);
        }
        break;
    case DYN_SUB:
        chan_name(w->channel, ch, sizeof ch);
        age[0] = '\0';
        if (w->changed_s && now >= w->changed_s) {
            svc_mesh_fmt_age(age, sizeof age, now - w->changed_s);
        }
        snprintf(out, cap, "%s \xC2\xB7 %s%s%s", node_label(w->from, who, sizeof who), ch,
            age[0] ? " \xC2\xB7 " : "", age);
        break;
    }
}

/* Re-derive every registered text that changed. Returns a bit per view that has a
 * pin which is no longer active. Cheap enough to call every tick; it does its work
 * every few seconds, which is finer than the minute the text has. */
static unsigned dyn_tick(void)
{
    static uint32_t last;
    if (last && lv_tick_elaps(last) < 5000) {
        return 0;
    }
    last = lv_tick_get();
    unsigned expired = 0;
    const uint32_t now = now_s();
    for (int i = 0; i < s_dyn_n; i++) {
        if (!s_dyn[i].label) {
            continue;
        }
        const mesh_wp_t *w = mesh_wps_find(s_dyn[i].id);
        if (!w || !mesh_wp_active(w, now)) {
            expired |= 1u << s_dyn[i].view;
            continue;
        }
        char text[200];
        dyn_format(w, (dyn_kind_t)s_dyn[i].kind, text, sizeof text);
        const char *have = lv_label_get_text(s_dyn[i].label);
        if (!have || strcmp(have, text) != 0) {
            lv_label_set_text(s_dyn[i].label, text);
        }
    }
    return expired;
}

/* ---------------------------------------------------------------- helpers -- */

/* "hace 4 min". Coarse on purpose: a node heard eleven days ago is not usefully
 * different from one heard twelve, and the precision would imply we know more
 * than we do about a clock that only syncs when a GNSS fix lands. */
static void ago(char *out, size_t cap, uint32_t then_s, uint32_t now_s)
{
    if (then_s == 0 || now_s < then_s) {
        snprintf(out, cap, "—");
        return;
    }
    const uint32_t d = now_s - then_s;
    if (d < 90) {
        snprintf(out, cap, "%us", (unsigned)d);
    } else if (d < 5400) {
        snprintf(out, cap, "%um", (unsigned)(d / 60));
    } else if (d < 172800) {
        snprintf(out, cap, "%uh", (unsigned)(d / 3600));
    } else {
        snprintf(out, cap, "%ud", (unsigned)(d / 86400));
    }
}

/* "2 saltos" / "directo" / "—". Never "0 saltos": mesh_header_hops_away()
 * reports -1 for a sender that did not tell us, and showing that as zero would
 * claim a direct neighbour we cannot claim. */
static void hops_text(char *out, size_t cap, int hops)
{
    if (hops < 0) {
        snprintf(out, cap, "%s", M(M_UNKNOWN));
    } else if (hops == 0) {
        snprintf(out, cap, "%s", M(M_DIRECTLNK));
    } else if (hops == 1) {
        snprintf(out, cap, "1 %s", M(M_HOP));
    } else {
        snprintf(out, cap, "%d %s", hops, M(M_HOPS));
    }
}

/* ------------------------------------------------------------------ look -- *
 *
 * ONE PALETTE, NAMED, so every screen agrees on what a card is. Violet is
 * the accent because it is the app's own colour on Home; red is kept for what
 * went wrong and nothing else, so an unread count does not look like a
 * failure. The surfaces step down on the AMOLED, where the ground is true
 * black (os_ui_color_bg) and the TFT's near-black cards would float. */
#define C_T1       0xe8ecf1   /* text */
#define C_T2       0x9aa4b0   /* secondary text */
#define C_T3       0x6b7583   /* captions, placeholders */
#define C_ACC      0x7b61ff   /* the accent: selection, primary action, unread */
#define C_ACC_DIM  0x2a2456   /* the accent behind something, not under it */
#define C_ACC_TXT  0xc8beff   /* text and glyphs on C_ACC_DIM */
#define C_MINE     0x5b47e0   /* our own bubbles */
#define C_MINE_TXT 0xd6d0ff   /* clock and ticks on them */
#define C_OK       0x46c46e
#define C_WARN     0xe5a03a
/* A detection sensor's mark: Material's "radar" (U+F04E), already in the icon
 * fonts as the Remote ID app's symbol, rather than a font regeneration for one
 * more glyph that would read the same. */
#define SYM_SENSOR AETHER_SYM_REMOTEID
/* A mesh beacon: Material's "settings_input_antenna" (U+E8BF), a transmitter,
 * already in the fonts as the Sub-GHz app's symbol. */
#define SYM_BEACON AETHER_SYM_SUBGHZ
#define C_BAD      0xf0605d
#define C_WARN_DIM 0x3a2a10
#define C_BAD_DIM  0x3a1618
#define C_OK_DIM   0x12301c

#define EDGE   24         /* UI-DESIGN §6 "m": the content's distance from the glass */
#define ROW_H  112        /* §2 "comfortable": a list row with an avatar */
#define AVATAR 72
#define RAIL_W 112

static uint32_t c_s1(void)
{
    return os_ui_panel_amoled() ? 0x10141a : 0x151b23;
}
static uint32_t c_s2(void)
{
    return os_ui_panel_amoled() ? 0x1a2029 : 0x1e2631;
}
static uint32_t c_ln(void)
{
    return os_ui_panel_amoled() ? 0x222a35 : 0x252e3a;
}

static bool screen_wide(void)
{
    return lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
}

/* A bare layout container: no style, no scroll, no tap. LVGL containers are
 * clickable by default and swallow the taps meant for the row around them. */
static lv_obj_t *box(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_clickable(o, false);
    return o;
}

static lv_obj_t *text(lv_obj_t *parent, const char *t, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, t);
    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), LV_PART_MAIN);
    return l;
}

/* A glyph from our Material set. The text faces do not carry them. */
static lv_obj_t *glyph(lv_obj_t *parent, const char *sym, const lv_font_t *font, uint32_t colour)
{
    return text(parent, sym, font, colour);
}

static lv_obj_t *line(lv_obj_t *parent, const char *t, uint32_t colour)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, t);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_color(l, lv_color_hex(colour), LV_PART_MAIN);
    return l;
}

/* A grouped card, the way Settings draws its sections: one rounded surface,
 * rows inside it, hairlines between them. Clipped, so a row's pressed state
 * and a swipe row's trash keep to the corners. */
static lv_obj_t *group_card(lv_obj_t *parent)
{
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_remove_style_all(c);
    lv_obj_set_width(c, LV_PCT(100));
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(c, lv_color_hex(c_s1()), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(c, 24, LV_PART_MAIN);
    lv_obj_set_style_clip_corner(c, true, LV_PART_MAIN);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(c, false);
    lv_obj_set_clickable(c, false);
    return c;
}

/* The hairline between two rows of a card, starting where the text does. */
static void hairline(lv_obj_t *card, int32_t inset)
{
    lv_obj_t *h = box(card);
    lv_obj_set_size(h, LV_PCT(100), 2);
    lv_obj_set_style_margin_left(h, inset, LV_PART_MAIN);
    lv_obj_set_style_bg_color(h, lv_color_hex(c_ln()), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(h, LV_OPA_COVER, LV_PART_MAIN);
}

/* A row's own look: transparent on its card, the second surface while pressed. */
static void row_style(lv_obj_t *r)
{
    lv_obj_set_style_bg_color(r, lv_color_hex(c_s2()), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_style_radius(r, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(r, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(r, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(r, 20, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(r, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_column(r, 20, LV_PART_MAIN);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(r, false);
}

/* The column between an avatar and whatever sits at the right of a row. */
static lv_obj_t *row_middle(lv_obj_t *row)
{
    lv_obj_t *m = box(row);
    lv_obj_set_width(m, 0);
    lv_obj_set_flex_grow(m, 1);
    lv_obj_set_height(m, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(m, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(m, 4, LV_PART_MAIN);
    return m;
}

/* A section heading above a card: caption size, quiet colour. */
static lv_obj_t *section_label(lv_obj_t *parent, const char *t)
{
    lv_obj_t *l = text(parent, t, &aether_font_20, C_T3);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_pad_left(l, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_top(l, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(l, 8, LV_PART_MAIN);
    return l;
}

/* --- who: avatars ------------------------------------------------------------
 *
 * EVERY NODE GETS A COLOUR, the way the phone apps give one: derived from its
 * number, so the same node is the same colour in the list, on its detail and
 * beside its name in every thread -- recognisable before the name is read. */
static uint32_t node_colour(uint32_t num)
{
    static const uint32_t hues[] = {
        0x2bb3a3,
        0xe0a33a,
        0xd9608c,
        0x4c8df6,
        0x4cb860,
        0xe0734f,
        0xa78bfa,
        0x38bdf8,
    };
    return hues[(num * 2654435761u) >> 29];
}

/* What goes inside the circle: the short name Meshtastic already gives every
 * node, or the last four hex digits of its number, which is what that short
 * name defaults to on a node nobody has named. */
static void avatar_text(uint32_t num, char *out, size_t cap)
{
    const mesh_node_t *n = num ? mesh_nodedb_find(num) : NULL;
    if (n && n->short_name[0]) {
        snprintf(out, cap, "%s", n->short_name);
    } else {
        snprintf(out, cap, "%04x", (unsigned)(num & 0xffff));
    }
}

static lv_obj_t *node_avatar(lv_obj_t *parent, uint32_t num, int32_t size)
{
    lv_obj_t *a = box(parent);
    lv_obj_set_size(a, size, size);
    lv_obj_set_style_radius(a, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(a, lv_color_hex(node_colour(num)), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(a, LV_OPA_COVER, LV_PART_MAIN);
    char t[24];
    avatar_text(num, t, sizeof t);
    lv_obj_t *l = text(a, t, size >= 96 ? &aether_font_32 : &aether_font_20, 0x0b0f14);
    lv_obj_center(l);
    return a;
}

/* A channel is a place, not a person: a rounded square with a hash. */
static lv_obj_t *channel_avatar(lv_obj_t *parent, int32_t size)
{
    lv_obj_t *a = box(parent);
    lv_obj_set_size(a, size, size);
    lv_obj_set_style_radius(a, size * 28 / 100, LV_PART_MAIN);
    lv_obj_set_style_bg_color(a, lv_color_hex(C_ACC_DIM), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(a, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_t *g = glyph(a, AETHER_SYM_TAG, size >= 96 ? &aether_icons_40 : &aether_icons_28, C_ACC_TXT);
    lv_obj_center(g);
    return a;
}

/* --- who can read it ---------------------------------------------------------
 *
 * One label and one colour per state, and no sentence explaining it: the
 * label is the information. Channels by their key (mesh_psk_kind, which has a
 * host test against the published default key); direct messages by whether we
 * hold the other node's public key, which is the difference between end-to-end
 * and not being able to send at all. */
typedef struct {
    const char *sym;
    int label;
    uint32_t fg, bg;
} sec_look_t;

static sec_look_t psk_security(const mesh_channel_t *c)
{
    switch (c ? mesh_psk_kind(c->psk, c->psk_len) : MESH_PSK_NONE) {
    case MESH_PSK_NONE:
        return (sec_look_t){AETHER_SYM_NO_ENCRYPTION, M_SEC_NONE, C_BAD, C_BAD_DIM};
    case MESH_PSK_KNOWN: {
        const bool standard = (c->psk_len == 1 && c->psk[0] == 1) ||
                              (c->psk_len == sizeof MESH_DEFAULT_PSK &&
                                  !memcmp(c->psk, MESH_DEFAULT_PSK, sizeof MESH_DEFAULT_PSK));
        return (sec_look_t){AETHER_SYM_LOCK_OPEN, standard ? M_SEC_DEFAULT : M_SEC_KNOWN, C_WARN, C_WARN_DIM};
    }
    case MESH_PSK_WEAK:
        return (sec_look_t){AETHER_SYM_LOCK, M_SEC_WEAK, C_WARN, C_WARN_DIM};
    case MESH_PSK_AES128:
        return (sec_look_t){AETHER_SYM_LOCK, M_SEC_AES128, C_OK, C_OK_DIM};
    default:
        return (sec_look_t){AETHER_SYM_LOCK, M_SEC_AES256, C_OK, C_OK_DIM};
    }
}

static sec_look_t channel_security(uint8_t ch)
{
    return psk_security(ch < MESH_CHANNEL_SLOTS ? &s_cfg.channels[ch] : NULL);
}

static sec_look_t direct_security(uint32_t node)
{
    if (!mesh_nodedb_messageable(node)) {
        return (sec_look_t){AETHER_SYM_KEY_OFF, M_SEC_UNMESSAGEABLE, C_T2, 0x262c35};
    }
    if (mesh_nodedb_has_pkc(node)) {
        return (sec_look_t){AETHER_SYM_ENCRYPTED, M_SEC_E2E, C_OK, C_OK_DIM};
    }
    return (sec_look_t){AETHER_SYM_KEY_OFF, M_SEC_WAITKEY, C_T2, 0x262c35};
}

static sec_look_t conv_security(const mesh_conv_t *c)
{
    return c->dm ? direct_security(c->node) : psk_security(conv_chan(c));
}

/* The state as a pill: glyph and label on a tint of their own colour. */
static lv_obj_t *security_chip(lv_obj_t *parent, sec_look_t s, bool big)
{
    lv_obj_t *p = box(parent);
    lv_obj_set_size(p, LV_SIZE_CONTENT, big ? 56 : 44);
    lv_obj_set_style_radius(p, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(p, lv_color_hex(s.bg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(p, big ? 22 : 16, LV_PART_MAIN);
    lv_obj_set_style_pad_column(p, 10, LV_PART_MAIN);
    lv_obj_set_flex_flow(p, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(p, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    glyph(p, s.sym, big ? &aether_icons_28 : &aether_icons_20, s.fg);
    text(p, M(s.label), big ? &aether_font_26 : &aether_font_20, s.fg);
    return p;
}

/* DELIVERY AS A GLYPH, the way a phone messenger draws it.
 *
 * The three states carry more meaning than "sent" ever could, and spelling
 * them out cost a whole line of a 540 px screen per message. The mapping is
 * the familiar one, and it keeps the distinction the model exists for:
 *
 *   clock       in flight
 *   one tick    left our antenna -- all anybody can say about a BROADCAST,
 *               because nobody acknowledges one
 *   two ticks   somebody acknowledged it; only a direct message earns this
 *   cross       the mesh gave up
 *
 * Returns the glyph and writes its colour out, for a glyph on the page (the
 * conversation list) or on our own violet bubble. Never NULL. */
static const char *state_icon(const mesh_hist_t *m, uint32_t *colour, bool on_bubble)
{
    switch (m->state) {
    case MESH_MSG_SENDING:
        *colour = on_bubble ? C_MINE_TXT : C_T2;
        return AETHER_SYM_CLOCK;
    case MESH_MSG_DELIVERED:
        if (m->conv.dm) {
            *colour = on_bubble ? 0xffffff : C_OK;
            return AETHER_SYM_CHECK_ALL;
        }
        *colour = on_bubble ? C_MINE_TXT : C_T2;
        return AETHER_SYM_CHECK;
    default:
        *colour = on_bubble ? 0xffc2bf : C_BAD;
        return AETHER_SYM_CLOSE;
    }
}

/* The glyph as a label in the icon face. The text font has no tick in it. */
static lv_obj_t *state_label(lv_obj_t *parent, const mesh_hist_t *m, bool on_bubble)
{
    uint32_t colour = C_T2;
    const char *sym = state_icon(m, &colour, on_bubble);
    return glyph(parent, sym, &aether_icons_20, colour);
}

/* A full-width action: the accent for the one that matters, the second surface
 * for the rest. 96 px, the standard target. */
static lv_obj_t *wide_button(
    lv_obj_t *parent, const char *sym, const char *label, bool primary, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(primary ? C_ACC : c_s2()), LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(c_s1()), LV_PART_MAIN | LV_STATE_DISABLED);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(b, 12, LV_PART_MAIN);
    if (cb) {
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    }
    if (sym) {
        glyph(b, sym, &aether_icons_28, primary ? 0xffffff : C_T1);
    }
    lv_obj_t *l = text(b, label, &aether_font_26, primary ? 0xffffff : C_T1);
    lv_obj_set_style_text_color(l, lv_color_hex(C_T3), LV_PART_MAIN | LV_STATE_DISABLED);
    return b;
}

/* "Empty" and "broken" look identical on a radio. Saying the radio is on is
 * the difference between waiting and going to look for a fault -- so an empty
 * view says what is missing and why, centred where the list would be. */
static void empty(lv_obj_t *root, const char *what, const char *why)
{
    lv_obj_t *c = box(root);
    lv_obj_set_width(c, LV_PCT(100));
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_ver(c, 48, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(c, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_row(c, 12, LV_PART_MAIN);
    lv_obj_t *t = text(c, what, &aether_font_26, C_T1);
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_t *l = text(c, why, &aether_font_20, C_T2);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
}

/* A key and a value on one row of a card: the detail screens' table. */
static lv_obj_t *kv_row(lv_obj_t *card, const char *k, const char *v, uint32_t colour)
{
    if (lv_obj_get_child_count(card) > 0) {
        hairline(card, 24);
    }
    lv_obj_t *row = box(card);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(row, 80, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(row, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(row, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_column(row, 16, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    text(row, k, &aether_font_26, C_T2);

    lv_obj_t *b = text(row, v, &aether_font_26, colour);
    lv_label_set_long_mode(b, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(b, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_set_width(b, 0);
    lv_obj_set_flex_grow(b, 1);
    return b;
}

/* --- the frame every view sits in --------------------------------------------
 *
 * THREE SECTIONS, AND THEY STAY IN SIGHT. Chats, Nodes and Pins are the app's
 * places, and they always fit a portrait screen. Portrait shows them as a
 * segmented control on the section's own screen; landscape gives them a rail
 * down the left of EVERY view -- a node's detail still says "Nodes" beside it.
 * Back pops one view and keeps the list as it was left; the rail goes to the
 * top of a section from anywhere.
 *
 * Each view is root = [rail | body]. The rail is built in both orientations
 * and only shown on its side, so a rotation is a change of flags and flow --
 * never a rebuild inside SIZE_CHANGED, which is the layout that never settles. */
typedef enum {
    SEC_CHATS = 0,
    SEC_NODES,
    SEC_PINS,
    SEC_OWN,
    SEC_COUNT
} mesh_sec_t;
static mesh_sec_t s_sec;
/* A conversation to open on the next on_create(): set by an alert's Open. */
static mesh_conv_t s_pending_open;
static bool s_pending_open_set;

static void section_go(mesh_sec_t sec);

static int unread_total(void);

static void rail_go_async(void *p)
{
    section_go((mesh_sec_t)(intptr_t)p);
}

/* From a timer, not from the tap: going to a section pops the very view whose
 * rail was tapped. */
static void rail_cb(lv_event_t *e)
{
    lv_async_call(rail_go_async, lv_event_get_user_data(e));
}

static const char *sec_label(mesh_sec_t s)
{
    if (s == SEC_CHATS) {
        return M(M_SEC_CHATS);
    }
    if (s == SEC_NODES) {
        return M(M_NODES);
    }
    if (s == SEC_PINS) {
        return M(M_PINS);
    }
    return N(N_MY_NODE);
}

static const char *sec_icon(mesh_sec_t s)
{
    if (s == SEC_CHATS) {
        return AETHER_SYM_MESH;
    }
    if (s == SEC_NODES) {
        return AETHER_SYM_NODES;
    }
    if (s == SEC_PINS) {
        return AETHER_SYM_PIN;
    }
    return AETHER_SYM_PERSON;
}

static lv_obj_t *count_badge(lv_obj_t *parent, int n, bool inverted)
{
    char t[16];
    snprintf(t, sizeof t, "%d", n);
    lv_obj_t *b = text(parent, t, &aether_font_20, inverted ? C_ACC : 0xffffff);
    lv_obj_set_style_bg_color(b, lv_color_hex(inverted ? 0xffffff : C_ACC), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(b, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(b, 2, LV_PART_MAIN);
    lv_obj_set_style_min_width(b, 36, LV_PART_MAIN);
    lv_obj_set_style_text_align(b, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    return b;
}

/* The Chats count on the rail, drawn, changed or removed to match `n`. The pill
 * holds the glyph first and the floating badge, when there is one, second. */
static void rail_badge_set(lv_obj_t *pill, int n)
{
    lv_obj_t *b = lv_obj_get_child_count(pill) > 1 ? lv_obj_get_child(pill, 1) : NULL;
    if (n <= 0) {
        if (b) {
            lv_obj_delete(b);
        }
        return;
    }
    if (b) {
        char t[16];
        snprintf(t, sizeof t, "%d", n);
        if (strcmp(lv_label_get_text(b), t) != 0) {
            lv_label_set_text(b, t);
        }
        return;
    }
    b = count_badge(pill, n, false);
    lv_obj_set_floating(b, true);
    /* Inside the item's width: the rail clips what crosses it. */
    lv_obj_align(b, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_obj_set_style_text_font(b, &aether_font_16, LV_PART_MAIN);
    lv_obj_set_style_min_width(b, 28, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(b, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(b, 0, LV_PART_MAIN);
    lv_obj_set_overflow_visible(pill, true);
    lv_obj_set_overflow_visible(lv_obj_get_parent(pill), true);
}

/* A pushed view builds its own rail once, so its count must be refreshed while
 * the view stays up: opening a conversation marks it read, and the badge beside
 * it would otherwise keep the old number until the thread was left. `root` is that view's root. */
static void rail_badge_sync(lv_obj_t *root)
{
    if (root == NULL || lv_obj_get_child_count(root) < 1) {
        return;
    }
    lv_obj_t *rail = lv_obj_get_child(root, 0);
    if (lv_obj_get_child_count(rail) <= SEC_CHATS) {
        return;
    }
    lv_obj_t *it = lv_obj_get_child(rail, SEC_CHATS);
    if (lv_obj_get_child_count(it) < 1) {
        return;
    }
    rail_badge_set(lv_obj_get_child(it, 0), unread_total());
}

static void rail_build(lv_obj_t *root, mesh_sec_t sel)
{
    lv_obj_t *rail = box(root);
    lv_obj_set_size(rail, RAIL_W, LV_PCT(100));
    lv_obj_set_flex_flow(rail, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(rail, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_top(rail, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_row(rail, 8, LV_PART_MAIN);
    lv_obj_set_style_border_side(rail, LV_BORDER_SIDE_RIGHT, LV_PART_MAIN);
    lv_obj_set_style_border_width(rail, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(rail, lv_color_hex(c_ln()), LV_PART_MAIN);
    const int unread = unread_total();
    for (int s = 0; s < SEC_COUNT; s++) {
        const bool on = (s == (int)sel);
        lv_obj_t *it = box(rail);
        lv_obj_set_size(it, RAIL_W - 8, 104);
        lv_obj_set_clickable(it, true);
        lv_obj_add_event_cb(it, rail_cb, LV_EVENT_CLICKED, (void *)(intptr_t)s);
        lv_obj_set_flex_flow(it, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(it, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(it, 6, LV_PART_MAIN);
        lv_obj_t *pill = box(it);
        lv_obj_set_size(pill, 80, 48);
        lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_bg_color(pill, lv_color_hex(C_ACC_DIM), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(pill, on ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_center(glyph(pill, sec_icon((mesh_sec_t)s), &aether_icons_28, on ? C_ACC_TXT : C_T2));
        lv_obj_t *l = text(it, sec_label((mesh_sec_t)s), &aether_font_20, on ? C_T1 : C_T2);
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_width(l, RAIL_W - 8);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        /* A single long word needs one ellipsized line; multiword labels may
         * use two lines without splitting a trailing letter onto its own. */
        lv_point_t label_size;
        lv_text_get_size(
            &label_size, sec_label((mesh_sec_t)s), &aether_font_20, 0, 0, RAIL_W - 8, LV_TEXT_FLAG_NONE);
        const int32_t label_height =
            strchr(sec_label((mesh_sec_t)s), ' ') ? label_size.y : aether_font_20.line_height;
        lv_obj_set_height(
            l, label_height > 2 * aether_font_20.line_height ? 2 * aether_font_20.line_height : label_height);
        if (s == SEC_CHATS) {
            rail_badge_set(pill, unread);
        }
    }
}

static void seg_cb(lv_event_t *e);

static void segment_badge_reach(lv_event_t *e)
{
    /* Overflowing children are clipped to the parent's extended draw bounds. */
    lv_event_set_ext_draw_size(e, 4);
}

/* Portrait's version of the rail: one control, four segments, on the
 * section's own screen. Drawn 80 px, each segment reached at 88. */
static void segmented_build(lv_obj_t *body, mesh_sec_t sel)
{
    lv_obj_t *seg = box(body);
    lv_obj_set_user_data(seg, (void *)&s_sec);      /* frame_layout hides it sideways */
    lv_obj_set_size(seg, LV_PCT(100), 80);
    lv_obj_set_style_margin_top(seg, 16, LV_PART_MAIN);
    lv_obj_set_style_margin_bottom(seg, 8, LV_PART_MAIN);
    lv_obj_set_style_radius(seg, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(seg, lv_color_hex(c_s1()), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(seg, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_pad_all(seg, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_column(seg, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(seg, LV_FLEX_FLOW_ROW);
    const int unread = unread_total();
    for (int s = 0; s < SEC_COUNT; s++) {
        const bool on = (s == (int)sel);
        lv_obj_t *b = box(seg);
        lv_obj_set_height(b, LV_PCT(100));
        lv_obj_set_width(b, 0);
        lv_obj_set_flex_grow(b, 1);
        lv_obj_set_clickable(b, true);
        lv_obj_set_ext_click_area(b, 12);
        lv_obj_add_event_cb(b, seg_cb, LV_EVENT_CLICKED, (void *)(intptr_t)s);
        lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_bg_color(b, lv_color_hex(C_ACC), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(b, on ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(b, 8, LV_PART_MAIN);
        lv_obj_t *l = text(b, sec_label((mesh_sec_t)s), &aether_font_26, on ? 0xffffff : C_T2);
        lv_obj_set_style_text_font(l, &aether_font_20, 0);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_width(l, 0);
        lv_obj_set_flex_grow(l, 1);
        os_ui_label_scroll_circular(l);

        if (s == SEC_CHATS && unread > 0) {
            /* Keep the caption centered in the whole segment. The count sits
             * above its right edge, outside the flex row's width calculation. */
            lv_obj_set_overflow_visible(b, true);
            lv_obj_add_event_cb(b, segment_badge_reach, LV_EVENT_REFR_EXT_DRAW_SIZE, NULL);
            lv_obj_refresh_ext_draw_size(b);
            lv_obj_t *badge = count_badge(b, unread, on);
            lv_obj_set_floating(badge, true);
            lv_obj_set_style_text_font(badge, &aether_font_16, LV_PART_MAIN);
            lv_obj_set_style_min_width(badge, 28, LV_PART_MAIN);
            lv_obj_set_style_pad_hor(badge, 6, LV_PART_MAIN);
            lv_obj_set_style_pad_ver(badge, 0, LV_PART_MAIN);
            lv_obj_align(badge, LV_ALIGN_TOP_RIGHT, 0, -4);
        }
    }
}

static void frame_layout(lv_obj_t *root)
{
    if (lv_obj_get_child_count(root) < 2) {
        return;
    }
    const bool wide = screen_wide();
    lv_obj_t *rail = lv_obj_get_child(root, 0);
    lv_obj_t *body = lv_obj_get_child(root, 1);
    lv_obj_set_flex_flow(root, wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_hidden(rail, !wide);
    lv_obj_set_size(body, wide ? 0 : LV_PCT(100), wide ? LV_PCT(100) : 0);
    lv_obj_t *first = lv_obj_get_child(body, 0);
    if (first && lv_obj_get_user_data(first) == (void *)&s_sec) {
        lv_obj_set_hidden(first, wide);
    }
}

static void frame_size_cb(lv_event_t *e)
{
    frame_layout(lv_event_get_target(e));
}

/* Lays the frame into a fresh view root and returns the body to build into. */
static lv_obj_t *frame(lv_obj_t *root, mesh_sec_t sec, bool segmented)
{
    lv_obj_set_style_pad_row(root, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(root, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(root, false);
    rail_build(root, sec);
    lv_obj_t *body = box(root);
    lv_obj_set_flex_grow(body, 1);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(body, EDGE, LV_PART_MAIN);
    if (segmented) {
        segmented_build(body, sec);
    }
    lv_obj_remove_event_cb(root, frame_size_cb);
    lv_obj_add_event_cb(root, frame_size_cb, LV_EVENT_SIZE_CHANGED, NULL);
    frame_layout(root);
    return body;
}

/* A body that scrolls as a whole: the detail screens. */
static void body_scrolls(lv_obj_t *body)
{
    /* CLICKABLE, OR THE DRAG GOES NOWHERE. LVGL hands a press to the nearest
     * clickable object under the finger and scrolls from there up; the cards,
     * tiles and labels in a detail are not clickable, and box() made this body
     * not clickable either, so a drag that started on the table found the view
     * root -- which does not scroll -- and only a drag begun on a button moved
     * the screen. */
    lv_obj_set_clickable(body, true);
    lv_obj_set_scrollable(body, true);
    lv_obj_set_scroll_dir(body, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(body, LV_SCROLLBAR_MODE_ACTIVE);
}

/* A detail screen's two halves: side by side on a wide screen, stacked on a
 * tall one. Same rule as the frame -- flags and flow on SIZE_CHANGED, nothing
 * created there. */
static void split_layout(lv_obj_t *split)
{
    if (lv_obj_get_child_count(split) < 2) {
        return;
    }
    const bool wide = screen_wide();
    lv_obj_t *a = lv_obj_get_child(split, 0);
    lv_obj_t *b = lv_obj_get_child(split, 1);
    lv_obj_set_flex_flow(split, wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(a, wide ? 400 : LV_PCT(100));
    lv_obj_set_width(b, wide ? 0 : LV_PCT(100));
    lv_obj_set_flex_grow(b, wide ? 1 : 0);
}

static void split_size_cb(lv_event_t *e)
{
    split_layout(lv_event_get_user_data(e));
}

static lv_obj_t *split_create(lv_obj_t *body, lv_obj_t **a, lv_obj_t **b)
{
    lv_obj_t *s = box(body);
    lv_obj_set_size(s, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_column(s, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s, 24, LV_PART_MAIN);
    lv_obj_set_flex_align(s, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    for (int i = 0; i < 2; i++) {
        lv_obj_t *c = box(s);
        lv_obj_set_height(c, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(c, 24, LV_PART_MAIN);
        if (i == 0) {
            *a = c;
        } else {
            *b = c;
        }
    }
    lv_obj_add_event_cb(body, split_size_cb, LV_EVENT_SIZE_CHANGED, s);
    split_layout(s);
    return s;
}

/* A screen title inside a detail body. */
static lv_obj_t *view_title(lv_obj_t *body, const char *t)
{
    lv_obj_t *l = text(body, t, &aether_font_32, C_T1);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_pad_top(l, 24, LV_PART_MAIN);
    return l;
}

/* A virtual os_list drawn as one card: the list's own surface, rounded and
 * clipped, no taller than its rows -- a short list is a short card, not a
 * card running to the bottom of the screen. */
static void list_as_card(lv_obj_t *list, int total, int32_t row_h)
{
    lv_obj_set_style_bg_color(list, lv_color_hex(c_s1()), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(list, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(list, 24, LV_PART_MAIN);
    lv_obj_set_style_clip_corner(list, true, LV_PART_MAIN);
    lv_obj_set_style_margin_bottom(list, 16, LV_PART_MAIN);
    const int32_t rows = total > 0 ? total * (row_h + 8) - 8 : 0;
    lv_obj_set_style_max_height(list, rows + lv_obj_get_style_pad_bottom(list, LV_PART_MAIN), LV_PART_MAIN);
}

/* A free-standing card for forms and standalone information. */
static lv_obj_t *row_card(lv_obj_t *parent)
{
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_set_width(c, LV_PCT(100));
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    /* §2's floor: a card is often the thing tapped. */
    lv_obj_set_style_min_height(c, OS_ROW_MIN, LV_PART_MAIN);
    lv_obj_set_style_bg_color(c, lv_color_hex(c_s1()), LV_PART_MAIN);
    lv_obj_set_style_border_width(c, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(c, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(c, 20, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(c, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_row(c, 4, LV_PART_MAIN);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_text_font(c, &aether_font_26, LV_PART_MAIN);   /* §7: body */
    lv_obj_set_scrollable(c, false);
    return c;
}

/* ---------------------------------------------------- the conversations -- */

/* Which conversations have anything in them, newest first. Built on demand
 * rather than kept: channel slots are bounded locally, and a cached index is
 * one more thing to invalidate. */
#define CONV_MAX 56
static mesh_conv_t s_conv[CONV_MAX];
static int s_conv_n;

/* CHANNELS FIRST, THEN PEOPLE -- as two groups rather than three filters.
 *
 * "All", "Channels" and "Directs" were chips: the same list three ways, one of
 * them always hiding the other two. There are up to 32 local channels and a
 * useful set of directs, so both fit in one scrolling list under their
 * headings, each group newest first. */
/* THE PROFILES KEPT ASIDE, newest first, each with something to bring back.
 * A kept set whose only channel is the untouched default and whose messages
 * have since aged out has nothing left; it is let go here, where it would
 * otherwise be listed as an empty row. */
static uint32_t s_kept_ids[MESH_PROFILES_MAX];
static int s_kept_n;
static uint32_t s_kept_open;     /* which profile the kept view shows */

static int kept_messages(uint32_t id, const mesh_config_t *p)
{
    int n = 0;
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        if (p->channels[i].enabled) {
            n += mesh_msgs_channel_count(id, (uint8_t)i);
        }
    }
    return n;
}

static void collect_kept(void)
{
    uint32_t empty_ids[MESH_PROFILES_MAX];
    int empty_n = 0;
    s_kept_n = 0;
    for (int i = mesh_profiles_count() - 1; i >= 0; i--) {
        const mesh_config_t *p = mesh_profiles_at(i);
        if (p == NULL) {
            continue;
        }
        const uint32_t id = mesh_config_profile_id(p);
        bool any = false;
        for (int k = 0; k < MESH_CHANNEL_SLOTS && !any; k++) {
            any = mesh_profiles_channel_kept(p, k, id);
        }
        if (any) {
            s_kept_ids[s_kept_n++] = id;
        } else {
            empty_ids[empty_n++] = id;
        }
    }
    for (int i = 0; i < empty_n; i++) {
        mesh_profiles_forget(empty_ids[i]);
    }
}

/* Appends a conversation to the list unless it is already there. */
static void conv_add(const mesh_conv_t *conv)
{
    for (int k = 0; k < s_conv_n; k++) {
        if (mesh_conv_same(&s_conv[k], conv)) {
            return;
        }
    }
    s_conv[s_conv_n++] = *conv;
}

static void collect_convs(void)
{
    s_conv_n = 0;
    /* Newest message first, so walking the history backwards gives the order
     * the list wants without a sort. */
    const int history_limit = CONV_MAX - MESH_CHANNEL_SLOTS;
    for (int i = mesh_msgs_count() - 1; i >= 0 && s_conv_n < history_limit; i--) {
        const mesh_hist_t *m = mesh_msgs_at(i);
        /* A channel of another radio profile is listed under that profile,
         * not among the live ones. */
        if (m->reaction || !mesh_conv_active(&m->conv)) {
            continue;
        }
        conv_add(&m->conv);
    }

    /* A saved direct chat survives bounded/expired message history. Keep its
     * row reachable so the person can write again or explicitly delete it. */
    for (int i = 0; i < mesh_nodedb_count() && s_conv_n < history_limit; i++) {
        const mesh_node_t *node = mesh_nodedb_at(i);
        if (!node || !node->has_chat) {
            continue;
        }
        const mesh_conv_t chat = {.dm = true, .node = node->num};
        conv_add(&chat);
    }

    /* AND EVERY CHANNEL WE ARE ON, TALKING OR NOT.
     *
     * This walked the message history and nothing else, so a channel joined a
     * minute ago was invisible until somebody else spoke on it -- which is
     * exactly backwards: the reason to add a channel is usually to say the
     * first thing on it. Appended after the ones with traffic, so the busy
     * conversations still come first. */
    for (int i = 0; i < MESH_CHANNEL_SLOTS && s_conv_n < CONV_MAX; i++) {
        if (!s_cfg.channels[i].enabled) {
            continue;
        }
        const mesh_conv_t ch = {.dm = false, .channel = (uint8_t)i, .node = 0};
        conv_add(&ch);
    }

    collect_kept();

    /* Stable partition: channels, then directs, each keeping its recency. */
    mesh_conv_t sorted[CONV_MAX];
    int n = 0;
    for (int pass = 0; pass < 2; pass++) {
        for (int k = 0; k < s_conv_n; k++) {
            if (s_conv[k].dm == (pass == 1)) {
                sorted[n++] = s_conv[k];
            }
        }
    }
    memcpy(s_conv, sorted, (size_t)n * sizeof s_conv[0]);
}

/* Every unread message, for the count on the Chats section. */
static int unread_total(void)
{
    int total = 0;
    mesh_conv_t seen[CONV_MAX];
    int n = 0;
    for (int i = mesh_msgs_count() - 1; i >= 0 && n < CONV_MAX; i--) {
        const mesh_hist_t *m = mesh_msgs_at(i);
        if (m == NULL || m->reaction || m->state != MESH_MSG_RECEIVED) {
            continue;
        }
        bool known = false;
        for (int k = 0; k < n; k++) {
            if (mesh_conv_same(&seen[k], &m->conv)) {
                known = true;
                break;
            }
        }
        if (known) {
            continue;
        }
        seen[n++] = m->conv;
        total += mesh_msgs_unread(&m->conv);
    }
    return total;
}

static const mesh_hist_t *last_in(const mesh_conv_t *c)
{
    for (int i = mesh_msgs_count() - 1; i >= 0; i--) {
        const mesh_hist_t *m = mesh_msgs_at(i);
        if (!m->reaction && mesh_conv_same(&m->conv, c)) {
            return m;
        }
    }
    return NULL;
}

static void conv_title(const mesh_conv_t *c, char *out, size_t cap)
{
    if (!c->dm) {
        /* A kept channel names itself after ITS profile's preset, not ours:
         * the default channel kept from LongFast is still "LongFast". */
        const mesh_channel_t *ch = conv_chan(c);
        const char *nm = ch ? mesh_channel_effective_name(ch) : "";
        /* No "#": the channel's avatar is the hash now. */
        snprintf(out, cap, "%s", nm[0] ? nm : "?");
        return;
    }
    const mesh_node_t *n = mesh_nodedb_find(c->node);
    char buf[48];
    snprintf(out, cap, "%s", n ? mesh_nodedb_name(n, buf, sizeof buf) : "");
    if (out[0] == '\0') {
        snprintf(out, cap, "!%08x", (unsigned)c->node);
    }
}

/* ------------------------------------------------------------- the thread -- */

static mesh_conv_t s_open;      /* which conversation the thread view shows */
static uint32_t s_reply_id;
static lv_obj_t *s_reply_preview;

/* A bubble. Ours on the right, theirs on the left, which is the one convention
 * everybody already knows and costs nothing to honour. */
/* HH:MM for a message, in the format this device is set to. A mesh thread is
 * read against somebody else's screen -- the reply that matters is the one that
 * came in at 17:28 -- and a bubble with no clock cannot be lined up with one. */
static void clock_text(char *out, size_t cap, uint32_t when_s)
{
    if (when_s == 0) {
        snprintf(out, cap, "--:--");
        return;
    }
    const time_t t = (time_t)when_s;
    struct tm tm;
    localtime_r(&t, &tm);
    if (os_time_is_24h()) {
        snprintf(out, cap, "%02d:%02d", tm.tm_hour, tm.tm_min);
    } else {
        const int h12 = tm.tm_hour % 12 == 0 ? 12 : tm.tm_hour % 12;
        snprintf(out, cap, "%d:%02d %s", h12, tm.tm_min, tm.tm_hour < 12 ? "AM" : "PM");
    }
}

static void bubble_long_cb(lv_event_t *e);

/* NAMES ARRIVE AFTER THE MESSAGES DO.
 *
 * A channel message is drawn the moment it lands, and at that point its sender
 * is usually still "!56852932" -- their NODEINFO comes minutes or hours later,
 * or when somebody presses "ask who this is". Rebuilding the thread to pick the
 * name up would throw away the scroll position and the keyboard, so each drawn
 * item keeps its sender label and senders_tick() repaints it in place;
 * bubble() hands the label back here, so every drawn bubble is covered, the
 * ones on screen included. */
static lv_obj_t *s_made_sender;

/* HOW MANY BUBBLES A THREAD BUILDS AT ONCE.
 *
 * The store holds 300 messages. Each bubble is a container, a wrapped label
 * and a state glyph, so building them all would lay out several hundred objects
 * before the screen appears -- slow, and the view would not reliably land on
 * the newest message, because the scroll is set before that much wrapped text
 * settles on a height.
 *
 * The newest THREAD_PAGE are drawn on open; scrolling near the top inserts
 * THREAD_BATCH more above, without moving what is being read.
 *
 * Both sizes are measured, on V1 in landscape: the pass that
 * opens a thread took 253 ms with 40 bubbles and 151 ms with 20; inserting 30
 * above held one LVGL pass for 172 ms, 10 for 82 ms -- against ~46 ms for a
 * plain scrolling frame on that panel. Most of it is laying out wrapped text,
 * so smaller batches, more often, are the cheaper stutter. */
#define THREAD_PAGE  20
#define THREAD_BATCH 10

static lv_timer_t *s_sender_timer;
static lv_timer_t *s_thread_timer;
static uint32_t s_thread_rev;
static uint32_t s_thread_wrev;

/* Who, inside a channel bubble. The clock moved down beside the delivery mark,
 * where a messenger keeps it; this line is the name alone, in the node's own
 * colour. `when` stays in the signature so the repaint compares like with like. */
static void sender_text(char *out, size_t cap, uint32_t num, uint32_t when)
{
    (void)when;
    char nm[48];
    const mesh_node_t *n = mesh_nodedb_find(num);
    if (n != NULL && (n->long_name[0] || n->short_name[0])) {
        snprintf(out, cap, "%s", mesh_nodedb_name(n, nm, sizeof nm));
    } else {
        snprintf(out, cap, "!%08x", (unsigned)num);
    }
}

/* Set by tl_draw() for the bubble being drawn: the previous entry is the same
 * sender a moment earlier, so this one joins it without repeating the name. */
static bool s_draw_cont;
/* The widest a bubble may grow, from the feed's width when the thread was laid
 * out: 85% in either orientation. The same cap keeps long messages readable
 * while making consistent use of the available conversation area. */
static int32_t s_bub_max = 400;

static void senders_tick(lv_timer_t *t);

static lv_obj_t *wp_bubble(lv_obj_t *root, const mesh_wp_t *w, const mesh_hist_t *m);
static void page_bubble_confirm_cb(lv_event_t *e);
static void page_drop_notes(const mesh_conv_t *conv);
static const char *page_state_text(const mesh_hist_t *m)
{
    if (!m->from) {
        int confirm_id;
        if (m->page_confirmed) {
            confirm_id = M_PAGE_CONFIRMED;
        } else if (m->page_late) {
            confirm_id = M_PAGE_LATE;
        } else {
            confirm_id = M_PAGE_WAIT;
        }
        return M(confirm_id);
    }
    if (!m->page_confirmed) {
        return M(M_PAGE_WAIT_RX);
    }
    int ack_id;
    if (m->page_ack_state == MESH_PAGE_ACK_DELIVERED) {
        ack_id = M_PAGE_ACK_SENT;
    } else if (m->page_ack_state == MESH_PAGE_ACK_FAILED) {
        ack_id = M_PAGE_ACK_FAILED;
    } else {
        ack_id = M_PAGE_ACK_PENDING;
    }
    return M(ack_id);
}

static void bubble_tags(lv_obj_t *b, const mesh_hist_t *m, bool mine, int32_t inner)
{
    /* AN ALERT STANDS OUT, and stays that way: a red edge and its word on top,
     * ours or theirs, long after the ringing has stopped. */
    if (m->alert) {
        lv_obj_set_style_border_color(b, lv_color_hex(C_BAD), LV_PART_MAIN);
        lv_obj_set_style_border_width(b, 3, LV_PART_MAIN);
        lv_obj_t *tag = box(b);
        lv_obj_set_size(tag, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(tag, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(tag, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(tag, 6, LV_PART_MAIN);
        const uint32_t col = mine ? 0xffc2bf : C_BAD;
        glyph(tag, AETHER_SYM_WARNING, &aether_icons_20, col);
        text(tag, M(M_ALERT), &aether_font_20, col);
    }
    if (m->paging) {
        lv_obj_set_width(b, s_bub_max);
        lv_obj_set_style_border_color(b, lv_color_hex(C_ACC), LV_PART_MAIN);
        lv_obj_set_style_border_width(b, 3, LV_PART_MAIN);
        lv_obj_t *tag = text(b, M(M_PAGE_SEND_OPT), &aether_font_20, mine ? C_MINE_TXT : C_ACC_TXT);
        lv_obj_set_width(tag, inner);
        lv_label_set_long_mode(tag, LV_LABEL_LONG_MODE_WRAP);
    }
}

static void bubble_sensor_tag(lv_obj_t *b, const mesh_hist_t *m, bool heartbeat)
{
    if (m->sensor) {
        if (!m->alert && !heartbeat) {
            lv_obj_set_style_border_color(b, lv_color_hex(C_WARN), LV_PART_MAIN);
            lv_obj_set_style_border_width(b, 2, LV_PART_MAIN);
        }
        lv_obj_t *tag = box(b);
        lv_obj_set_size(tag, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(tag, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(tag, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(tag, 6, LV_PART_MAIN);
        const uint32_t col = heartbeat ? C_T3 : C_WARN;
        glyph(tag, SYM_SENSOR, &aether_icons_20, col);
        text(tag, M(M_SENSOR), &aether_font_20, col);
    }
}

/* The quoted original a reply answers, or that it is missing. */
static void bubble_quote(lv_obj_t *b, const mesh_hist_t *m, bool mine, int32_t inner)
{
    if (m->reply_id) {
        const mesh_hist_t *original = mesh_msgs_find(&s_open, m->reply_id);
        char quote[120];
        if (original) {
            const mesh_node_t *sender = mesh_nodedb_find(original->from);
            char nm[48];
            const char *who;
            if (original->from == 0) {
                who = M(M_YOU);
            } else if (sender) {
                who = mesh_nodedb_name(sender, nm, sizeof nm);
            } else {
                who = NULL;
            }
            char fallback[16];
            if (!who) {
                snprintf(fallback, sizeof fallback, "!%08x", (unsigned)original->from);
                who = fallback;
            }
            snprintf(quote, sizeof quote, "↪ %s · %.65s", who, original->text);
        } else {
            snprintf(quote, sizeof quote, "↪ #%08x · %s", (unsigned)m->reply_id, M(M_ORIGINAL_MISSING));
        }
        lv_obj_t *q = text(b, quote, &aether_font_20, mine ? C_MINE_TXT : C_ACC_TXT);
        lv_label_set_long_mode(q, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_style_max_width(q, inner, LV_PART_MAIN);
    }
}

/* A page's delivery state, and the button that confirms it. */
static void bubble_page_state(lv_obj_t *b, const mesh_hist_t *m, bool mine, int32_t inner)
{
    if (m->paging) {
        if (mine && m->state == MESH_MSG_DELIVERED) {
            lv_obj_t *radio = text(b, M(M_PAGE_RADIO), &aether_font_20, C_MINE_TXT);
            lv_obj_set_width(radio, inner);
            lv_label_set_long_mode(radio, LV_LABEL_LONG_MODE_WRAP);
        }
        uint32_t state_color;
        if (m->page_confirmed && (!m->from || m->page_ack_state == MESH_PAGE_ACK_DELIVERED)) {
            state_color = C_OK;
        } else if (mine) {
            state_color = C_MINE_TXT;
        } else {
            state_color = C_T2;
        }
        lv_obj_t *st = text(b, page_state_text(m), &aether_font_20, state_color);
        lv_obj_set_width(st, inner);
        lv_label_set_long_mode(st, LV_LABEL_LONG_MODE_WRAP);
        if (!mine && (!m->page_confirmed || m->page_ack_state == MESH_PAGE_ACK_FAILED)) {
            lv_obj_t *go =
                wide_button(b, AETHER_SYM_CHECK, M(m->page_confirmed ? M_PAGE_RETRY : M_PAGE_CONFIRM), true,
                    page_bubble_confirm_cb, (void *)(uintptr_t)m->id);
            lv_obj_set_width(go, inner);
            lv_obj_set_height(go, OS_TOUCH_COMFY);
            lv_obj_t *label = lv_obj_get_child(go, 1);
            lv_obj_set_width(label, inner - 72);
            lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
            lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        }
    }
}

static void bubble_reactions(lv_obj_t *b, const mesh_hist_t *m, bool mine, int32_t inner)
{
    /* A reaction is a separate Meshtastic packet but reads as a chip on the
     * referenced message. Reactions whose original is missing use the compact
     * quoted bubble above so no received information disappears. */
    if (!m->reaction) {
        char glyphs[4][20] = {{0}};
        unsigned counts[4] = {0};
        int used = 0;
        for (int i = 0; i < mesh_msgs_count(); i++) {
            const mesh_hist_t *r = mesh_msgs_at(i);
            if (!r || !r->reaction || r->reply_id != m->id || !mesh_conv_same(&r->conv, &s_open)) {
                continue;
            }
            int j = 0;
            for (; j < used; j++) {
                if (!strcmp(glyphs[j], r->text)) {
                    break;
                }
            }
            if (j == used && used < 4) {
                size_t bytes = strnlen(r->text, sizeof glyphs[0] - 1);
                while (bytes && ((unsigned char)r->text[bytes] & 0xC0u) == 0x80u) {
                    bytes--;
                }
                memcpy(glyphs[used], r->text, bytes);
                glyphs[used][bytes] = '\0';
                used++;
            }
            if (j < 4) {
                counts[j]++;
            }
        }
        if (used) {
            lv_obj_t *chips = box(b);
            lv_obj_set_size(chips, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
            lv_obj_set_style_max_width(chips, inner, LV_PART_MAIN);
            lv_obj_set_flex_flow(chips, LV_FLEX_FLOW_ROW_WRAP);
            lv_obj_set_style_pad_column(chips, 6, LV_PART_MAIN);
            lv_obj_set_style_pad_row(chips, 4, LV_PART_MAIN);
            for (int j = 0; j < used; j++) {
                char chip[40];
                snprintf(chip, sizeof chip, "%.19s %u", glyphs[j], counts[j]);
                lv_obj_t *c = text(chips, chip, &aether_font_20, mine ? 0xffffff : C_T1);
                lv_obj_set_style_bg_color(c, lv_color_hex(mine ? 0x4a38c4 : c_ln()), LV_PART_MAIN);
                lv_obj_set_style_bg_opa(c, LV_OPA_COVER, LV_PART_MAIN);
                lv_obj_set_style_radius(c, LV_RADIUS_CIRCLE, LV_PART_MAIN);
                lv_obj_set_style_pad_hor(c, 10, LV_PART_MAIN);
                lv_obj_set_style_pad_ver(c, 2, LV_PART_MAIN);
            }
        }
    }
}

static void bubble_meta(lv_obj_t *b, const mesh_hist_t *m, bool mine)
{
    /* WHEN, AND -- FOR OURS -- WHAT BECAME OF IT, in the bubble's corner. Three
     * states and not two: an outgoing message that only ever said "sent" would
     * be claiming something the mesh never told us. See state_icon(). */
    lv_obj_t *meta = box(b);
    lv_obj_set_size(meta, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(meta, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(meta, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(meta, 6, LV_PART_MAIN);
    char when[16];
    clock_text(when, sizeof when, m->time_s);
    text(meta, when, &aether_font_20, mine ? C_MINE_TXT : C_T3);
    if (mine) {
        state_label(meta, m, true);
    }
}

/* One message, as one direct child of `root`, which is returned (NULL for a
 * reaction drawn as a chip on its original). The sender label, when there is
 * one to repaint, is left in s_made_sender. */
static lv_obj_t *bubble(lv_obj_t *root, const mesh_hist_t *m)
{
    s_made_sender = NULL;
    if (m->reaction && mesh_msgs_find(&s_open, m->reply_id)) {
        return NULL;
    }
    /* A pin shared in this chat, while it is still a pin we hold. Once it has
     * expired or been deleted the message is what it always was: its text. */
    if (m->wp_id) {
        const mesh_wp_t *w = mesh_wps_find(m->wp_id);
        if (w && mesh_wp_active(w, now_s())) {
            return wp_bubble(root, w, m);
        }
    }
    const bool mine = (m->from == 0);

    lv_obj_t *row = box(root);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_top(row, s_draw_cont ? 0 : 10, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, mine ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START,
        mine ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START);

    lv_obj_t *b = lv_obj_create(row);
    lv_obj_set_clickable(b, true);
    /* A TAP OPENS THE OPTIONS, on every message, ours or somebody else's. A
     * long press works too. */
    lv_obj_add_event_cb(b, bubble_long_cb, LV_EVENT_LONG_PRESSED, (void *)(uintptr_t)m->id);
    lv_obj_add_event_cb(b, bubble_long_cb, LV_EVENT_SHORT_CLICKED, (void *)(uintptr_t)m->id);
    lv_obj_set_size(b, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_max_width(b, s_bub_max, LV_PART_MAIN);
    /* Wide enough for its own clock and ticks, however short the message. */
    lv_obj_set_style_min_width(b, 150, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(mine ? C_MINE : c_s2()), LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(mine ? 0x4a38c4 : c_ln()), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_style_border_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(b, 28, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(b, 20, LV_PART_MAIN);
    lv_obj_set_style_pad_top(b, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(b, 10, LV_PART_MAIN);
    /* The name, quote, text, reactions and clock are separate rows. Without a
     * layout the labels all start at the same origin and overlap. */
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(b, 4, LV_PART_MAIN);
    lv_obj_set_scrollable(b, false);
    const int32_t inner = s_bub_max - 40;

    bubble_tags(b, m, mine, inner);
    /* A SENSOR, NOT A PERSON: the radar mark and the word above the text, in
     * amber with an amber edge for an event. A heartbeat ("state: 0") is the
     * sensor saying it is alive -- drawn quiet, because it is not news. */
    const bool heartbeat = m->sensor == MESH_SENSOR_STATE;
    bubble_sensor_tag(b, m, heartbeat);

    /* WHO, IN THEIR COLOUR, AND ONLY WHEN IT CHANGES. On a channel the sender
     * heads the bubble; a run of messages from one node a moment apart shows it
     * once. In a direct the title already says who. */
    if (!mine && !s_open.dm && !s_draw_cont) {
        char who[80];
        sender_text(who, sizeof who, m->from, m->time_s);
        lv_obj_t *l = text(b, who, &aether_font_20, node_colour(m->from));
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_style_max_width(l, inner, LV_PART_MAIN);
        s_made_sender = l;
    }

    bubble_quote(b, m, mine, inner);
    uint32_t color;
    if (mine) {
        color = 0xffffff;
    } else if (heartbeat) {
        color = C_T2;
    } else {
        color = C_T1;
    }
    lv_obj_t *t = text(b, m->text, heartbeat ? &aether_font_20 : &aether_font_26, color);
    lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_max_width(t, inner, LV_PART_MAIN);
    bubble_page_state(b, m, mine, inner);

    bubble_reactions(b, m, mine, inner);

    bubble_meta(b, m, mine);
    return row;
}

/* A WAYPOINT IN THE CHANNEL'S THREAD. Not a message -- it is not in the message
 * store and cannot be replied to -- but it arrived on this channel at a time,
 * and a conversation that skipped "meet here" would read as though nothing had
 * been said. Drawn where its last change falls among the messages, with the
 * purple edge the map's pins have, and one tap into its detail. */
static void wp_bubble_cb(lv_event_t *e)
{
    wp_open((uint32_t)(uintptr_t)lv_event_get_user_data(e));
}

static void wp_bubble_map_cb(lv_event_t *e)
{
    wp_show_map((uint32_t)(uintptr_t)lv_event_get_user_data(e));
}

static lv_obj_t *wp_bubble(lv_obj_t *root, const mesh_wp_t *w, const mesh_hist_t *m)
{
    s_made_sender = NULL;
    /* `m` is the message that carried the pin when it was shared in a direct
     * chat: it owns the sender, the time and the delivery state. Without one this
     * is a broadcast pin placed in the channel's thread by its last change. */
    const uint32_t from = m ? m->from : w->from;
    const uint32_t when = m ? m->time_s : w->changed_s;
    const bool mine = (from == 0);
    lv_obj_t *row = box(root);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_top(row, 10, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, mine ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START,
        mine ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START);

    lv_obj_t *b = lv_obj_create(row);
    lv_obj_set_clickable(b, true);
    lv_obj_add_event_cb(b, wp_bubble_cb, LV_EVENT_SHORT_CLICKED, (void *)(uintptr_t)w->id);
    lv_obj_set_width(b, s_bub_max);
    lv_obj_set_height(b, LV_SIZE_CONTENT);
    /* The purple edge the map's pins have: a place, not a message. */
    lv_obj_set_style_bg_color(b, lv_color_hex(mine ? C_MINE : c_s2()), LV_PART_MAIN);
    lv_obj_set_style_border_color(b, lv_color_hex(C_ACC), LV_PART_MAIN);
    lv_obj_set_style_border_width(b, 2, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(b, 28, LV_PART_MAIN);
    lv_obj_set_style_pad_all(b, 16, LV_PART_MAIN);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(b, 8, LV_PART_MAIN);
    lv_obj_set_scrollable(b, false);

    if (!mine && !(m && s_open.dm)) {
        char who[80];
        sender_text(who, sizeof who, from, when);
        lv_obj_t *l = text(b, who, &aether_font_20, node_colour(from));
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_width(l, LV_PCT(100));
        s_made_sender = l;
    }

    lv_obj_t *head = box(b);
    lv_obj_set_size(head, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(head, 12, LV_PART_MAIN);
    icon_slot(head, w->icon, 48, 40);
    lv_obj_t *nm = text(head, w->name, &aether_font_26, mine ? 0xffffff : C_T1);
    lv_label_set_long_mode(nm, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(nm, 0);
    lv_obj_set_flex_grow(nm, 1);

    if (w->desc[0]) {
        lv_obj_t *d = line(b, w->desc, mine ? C_MINE_TXT : C_T2);
        lv_label_set_long_mode(d, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_style_text_font(d, &aether_font_20, LV_PART_MAIN);
    }
    char rel[64];
    char exp[64];
    char meta[160];
    const uint32_t now = now_s();
    svc_mesh_fmt_expiry(exp, sizeof exp, w->expire_s, now);
    if (svc_mesh_fmt_relative(rel, sizeof rel, w->lat, w->lon)) {
        snprintf(meta, sizeof meta, "%s · %s", rel, exp);
    } else {
        snprintf(meta, sizeof meta, "%s", exp);
    }
    lv_obj_t *ml = line(b, meta, mine ? C_MINE_TXT : C_T2);
    lv_label_set_long_mode(ml, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(ml, &aether_font_20, LV_PART_MAIN);
    dyn_add(ml, w->id, DYN_META, VIEW_THREAD);
    if (!m && mine && w->tx != MESH_WP_TX_NONE) {
        lv_obj_t *st = line(b, wp_state_text(w->tx), wp_state_colour(w->tx));
        lv_obj_set_style_text_font(st, &aether_font_20, LV_PART_MAIN);
    }

    lv_obj_t *go =
        wide_button(b, AETHER_SYM_MAPS, M(M_SHOW_MAP), false, wp_bubble_map_cb, (void *)(uintptr_t)w->id);
    if (mine) {
        lv_obj_set_style_bg_color(go, lv_color_hex(0x4a38c4), LV_PART_MAIN);
    }

    /* When, and for a pin shared in a direct, what became of it. */
    lv_obj_t *mt = box(b);
    lv_obj_set_size(mt, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(mt, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(mt, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(mt, 6, LV_PART_MAIN);
    char clock[16];
    clock_text(clock, sizeof clock, when);
    text(mt, clock, &aether_font_20, mine ? C_MINE_TXT : C_T3);
    if (m && mine) {
        state_label(mt, m, true);
    }
    return row;
}

#define TL_MAX       (MESH_MSGS_MAX + MESH_WPS_MAX)
#define AT_BOTTOM_PX 24      /* this close to the end counts as reading the end */

typedef struct {
    uint32_t id;        /* message packet id, or waypoint id */
    uint32_t from;
    uint32_t when;
    uint32_t sig;       /* everything its drawing depends on */
    int16_t at;        /* index in the message store, valid until it next moves */
    bool wp;        /* a channel pin rather than a message */
    bool received;  /* somebody else's message, the kind that is unread */
    uint32_t prof;      /* radio profile it went over; 0 for a pin */
} tl_entry_t;

typedef struct {
    tl_entry_t e;
    lv_obj_t *obj;     /* its row, a direct child of the feed */
    lv_obj_t *sender;  /* repainted when a name arrives; NULL when there is none */
} th_item_t;

EXT_RAM_BSS_ATTR static tl_entry_t s_tl[TL_MAX];
EXT_RAM_BSS_ATTR static th_item_t s_items[TL_MAX];
static int s_tl_n;
static int s_items_n;
static int s_first;          /* timeline index of s_items[0] */
static tl_entry_t s_div;            /* first unread when the thread was opened */
static bool s_div_set;
static lv_obj_t *s_div_obj;
static lv_obj_t *s_head;           /* "loading earlier" / "start of the conversation" */
static lv_obj_t *s_history_wait_label;
static lv_obj_t *s_jump, *s_jump_badge;
static int s_jump_new;       /* unread after the persisted reading position */
static lv_timer_t *s_load_timer;
static lv_timer_t *s_history_timer;
static bool s_thread_waiting_history;
static bool s_th_busy;        /* our own scrolling is not the reader's */

static lv_obj_t *s_send_btn;
static int s_compose_block;
static lv_obj_t *s_compose, *s_tx_err, *s_thread_root, *s_compose_bar, *s_share_btn;
static lv_timer_t *s_reflow_timer;   /* see feed_size_cb() */
static int s_thread_depth;          /* the view depth the thread was pushed at */
static lv_obj_t *s_thread_view;      /* the thread's view root, whose rail carries the Chats count */
static bool s_thread_seen;           /* what svc_mesh was last told: see thread_visible() */
static int32_t s_feed_w;
static void share_open_cb(lv_event_t *e);

/* Why a message did not go, as a band above the compose bar -- present only
 * while there is something to say. */
static void tx_err_set(const char *t)
{
    if (s_tx_err == NULL) {
        return;
    }
    lv_label_set_text(s_tx_err, t ? t : "");
    lv_obj_set_hidden(s_tx_err, t == NULL || t[0] == '\0');
}

/* Preserve drafts while the byte budget or a peer's capability blocks sending. */
static void compose_refresh(bool editing)
{
    if (!s_compose || !s_send_btn) {
        return;
    }
    const bool declined = s_open.dm && !mesh_nodedb_messageable(s_open.node);
    const bool paused = svc_mesh_discovery_active();
    const bool no_key = s_open.dm && !svc_mesh_can_dm(s_open.node);
    const size_t bytes = strlen(lv_textarea_get_text(s_compose));
    const size_t limit = svc_mesh_text_limit(&s_open, s_reply_id, false, false);
    int block;
    if (paused) {
        block = 4;
    } else if (declined) {
        block = 1;
    } else if (no_key) {
        block = 2;
    } else if (bytes > limit) {
        block = 3;
    } else {
        block = 0;
    }
    if (block) {
        lv_obj_add_state(s_send_btn, LV_STATE_DISABLED);
    } else {
        lv_obj_remove_state(s_send_btn, LV_STATE_DISABLED);
    }
    if (no_key || paused) {
        lv_obj_add_state(s_compose, LV_STATE_DISABLED);
    } else {
        lv_obj_remove_state(s_compose, LV_STATE_DISABLED);
    }
    if (s_share_btn) {
        if (no_key || paused) {
            lv_obj_add_state(s_share_btn, LV_STATE_DISABLED);
        } else {
            lv_obj_remove_state(s_share_btn, LV_STATE_DISABLED);
        }
    }
    static size_t previous_bytes;
    static size_t previous_limit;
    if (!editing && block == s_compose_block && bytes == previous_bytes && limit == previous_limit) {
        return;
    }
    previous_bytes = bytes;
    previous_limit = limit;
    if (block == 4) {
        tx_err_set(J(J_PAUSED));
    } else if (block == 1) {
        tx_err_set(M(M_DM_UNMESSAGEABLE));
    } else if (block == 2) {
        tx_err_set(M(M_DM_WAITKEY));
    } else if (block == 3) {
        char note[160];
        snprintf(note, sizeof note, M(M_TX_BYTE_LIMIT), (unsigned)bytes, (unsigned)limit);
        tx_err_set(note);
    } else if (editing || s_compose_block) {
        tx_err_set(NULL);
    }
    s_compose_block = block;
}

static void compose_changed(lv_event_t *e)
{
    (void)e;
    compose_refresh(true);
}

static void reply_preview_update(void)
{
    compose_refresh(true);
    if (!s_reply_preview) {
        return;
    }
    if (!s_reply_id) {
        lv_obj_set_hidden(s_reply_preview, true);
        return;
    }
    const mesh_hist_t *m = mesh_msgs_find(&s_open, s_reply_id);
    char text[100];
    if (m) {
        snprintf(text, sizeof text, "↪ %.72s   ×", m->text);
    } else {
        snprintf(text, sizeof text, "↪ #%08x   ×", (unsigned)s_reply_id);
    }
    lv_label_set_text(s_reply_preview, text);
    lv_obj_set_hidden(s_reply_preview, false);
}

static void reply_cancel_cb(lv_event_t *e)
{
    (void)e;
    s_reply_id = 0;
    reply_preview_update();
}

/* THE ROOT IS REMEMBERED, NOT DEDUCED.
 *
 * Walking up a fixed number of parents from the tapped widget only works while
 * nobody changes the nesting; when it changes, a callback cleans and redraws
 * into whatever object happens to be that many levels up. A root that is handed
 * to on_create() does not need to be inferred from the tree afterwards. */
static void thread_sync(void);
static void thread_to_bottom(lv_anim_enable_t anim);

static lv_obj_t *s_main_root;      /* the tab screen */
static lv_obj_t *s_detail_root;    /* the node detail */

/* Only Pins and the direct thread's location picker need a fresh fix. A
 * channel or node view may use an existing fix without waking the receiver. */
static bool s_gnss_held;

static void gnss_sync(void)
{
    const bool needed = s_main_root && svc_gnss_enabled() &&
                        (s_thread_root ? s_open.dm && os_view_depth() == s_thread_depth : s_sec == SEC_PINS);
    if (needed == s_gnss_held) {
        return;
    }
    if (needed) {
        svc_gnss_acquire();
    } else {
        svc_gnss_release();
    }
    s_gnss_held = needed;
}

static bool s_send_long;      /* the long press on Send just opened its sheet */

/* What a refused send says. `fallback` covers the results the caller does not
 * expect from that kind of send. */
static const char *tx_error_text(svc_mesh_tx_t r, const char *fallback)
{
    switch (r) {
    case SVC_MESH_TX_NO_RADIO:
        return M(M_TX_NORADIO);
    case SVC_MESH_TX_BUSY:
        return M(M_TX_BUSY);
    case SVC_MESH_TX_DUTY_SPENT:
        return M(M_TX_DUTY);
    case SVC_MESH_TX_NO_CHANNEL:
        return M(M_TX_NOCHANNEL);
    case SVC_MESH_TX_UNMESSAGEABLE:
        return M(M_DM_UNMESSAGEABLE);
    case SVC_MESH_TX_NO_KEY:
        return M(M_DM_WAITKEY);
    default:
        return fallback;
    }
}

static void send_cb(lv_event_t *e)
{
    /* The release that ends a long press is still a click to LVGL: the sheet
     * it opened is the answer to that press, not a plain send. */
    if (e && lv_event_get_code(e) == LV_EVENT_CLICKED && s_send_long) {
        s_send_long = false;
        return;
    }
    if (!s_compose) {
        return;
    }
    const char *t = lv_textarea_get_text(s_compose);
    if (t == NULL || t[0] == '\0') {
        return;
    }

    const svc_mesh_tx_t r = svc_mesh_send_text_ref(&s_open, t, s_reply_id, false);
    if (r == SVC_MESH_TX_OK) {
        s_reply_id = 0;
        reply_preview_update();
        lv_textarea_set_text(s_compose, "");
        tx_err_set("");

        /* Drawn immediately, in SENDING. It is in the history already, and a
         * thread that showed nothing until the radio finished would look like
         * the tap had been lost -- which at SF12 is several seconds of looking
         * lost. The sync appends it rather than rebuilding the view, so the
         * keyboard survives. */
        if (s_thread_root != NULL) {
            thread_sync();
            /* And scroll to it: a message you cannot see was, from where the
             * person is sitting, not sent. */
            thread_to_bottom(LV_ANIM_ON);
        }
        return;
    }
    tx_err_set(tx_error_text(r, M(M_TX_LONG)));
}

/* The compose bar is the last child of a column, so padding at the bottom of
 * the root lifts it -- and the feed above it shrinks to match, which is what
 * keeps the newest message visible while somebody types a reply to it. */
static int32_t s_thread_kb_h;

static void thread_kb_cb(int32_t height)
{
    if (s_thread_root == NULL) {
        return;
    }
    /* os_input reports "no keyboard" on every hide, and with the physical
     * keyboard attached it hides when the compose field takes focus right after
     * the thread opened. Only a real change may move the feed -- otherwise it
     * snaps to the bottom and the first-unread position is lost. */
    if (height == s_thread_kb_h) {
        return;
    }
    s_thread_kb_h = height;
    lv_obj_t *root = lv_obj_get_parent(s_thread_root);
    if (root == NULL) {
        return;
    }

    /* PAD BY THE OVERLAP, NOT BY THE KEYBOARD.
     *
     * Padding by the keyboard's full height would leave a visible band of
     * nothing between the input and the keys -- the root already ends above the
     * bottom of the screen, so most of that padding would clear space that is
     * never covered.
     *
     * What is wanted is the part of the root the keyboard actually sits on top
     * of: its bottom edge in screen coordinates, minus where the keyboard
     * starts. Anything at or below zero means it does not reach us. */
    int32_t pad = 0;
    if (height > 0) {
        lv_area_t a;
        lv_obj_get_coords(root, &a);
        const int32_t kb_top = lv_display_get_vertical_resolution(NULL) - height;
        pad = a.y2 - kb_top;
        if (pad < 0) {
            pad = 0;
        }
    }
    lv_obj_set_style_pad_bottom(root, pad, LV_PART_MAIN);
    lv_obj_update_layout(root);
    lv_obj_scroll_to_y(s_thread_root, LV_COORD_MAX, LV_ANIM_OFF);
}

static void thread_gone(lv_event_t *e)
{
    (void)e;
    if (s_thread_seen) {
        s_thread_seen = false;
        svc_mesh_set_viewing(NULL);
    }
    os_input_set_kb_cb(NULL);       /* the screen is going; stop calling it */
    if (s_sender_timer) {
        lv_timer_delete(s_sender_timer);
        s_sender_timer = NULL;
    }
    if (s_thread_timer) {
        lv_timer_delete(s_thread_timer);
        s_thread_timer = NULL;
    }
    if (s_load_timer) {
        lv_timer_delete(s_load_timer);
        s_load_timer = NULL;
    }
    if (s_history_timer) {
        lv_timer_delete(s_history_timer);
        s_history_timer = NULL;
    }
    if (s_reflow_timer) {
        lv_timer_delete(s_reflow_timer);
        s_reflow_timer = NULL;
    }
    s_feed_w = 0;
    s_items_n = 0;
    s_head = s_history_wait_label = s_jump = s_jump_badge = s_div_obj = NULL;
    s_thread_waiting_history = false;
    s_thread_view = NULL;
    s_send_btn = NULL;
    s_compose_block = 0;
    s_thread_root = s_compose_bar = s_compose = s_tx_err = s_reply_preview = s_share_btn = NULL;
    s_reply_id = 0;
    gnss_sync();
}

/* The reference svc_mesh posts notifications under. The two have to agree, so
 * the format lives in one sentence in each file and nowhere else. */
static void conv_ref(const mesh_conv_t *c, char *out, size_t cap)
{
    if (c->dm) {
        snprintf(out, cap, "d%08x", (unsigned)c->node);
    } else {
        snprintf(out, cap, "c%d", (int)c->channel);
    }
}

/* ------------------------------------------------------------ the thread --
 *
 * THE THREAD IS A TIMELINE, AND IT CHANGES AT ITS ENDS.
 *
 * The store's revision is global, so a message on ANOTHER channel, or an
 * acknowledgement for another chat, moves it; redrawing the whole thread on
 * every move would clean out every bubble and drop whoever is reading back at
 * the newest one, every 700 ms on a busy mesh.
 *
 * So the conversation is laid out as one list, oldest first -- its messages,
 * with the channel's pins woven in by time -- and what is drawn is a run of it
 * that ends at the newest. A change is compared against what is drawn: new
 * entries are appended; an entry whose drawing depends on something that moved
 * (an acknowledgement, a reaction, a pin expiring) is redrawn where it stands;
 * and older entries are inserted above as the reader nears the top, with the
 * scroll corrected by their height so the bubble being read stays put. Only an
 * entry disappearing from the middle redraws the run, and then around whatever
 * was on screen. A conversation that did not change is not touched at all. */

/* The state above it -- TL_MAX, tl_entry_t, th_item_t, s_items -- is declared
 * with the thread's other globals, before thread_gone(), which resets it. */

static uint32_t mix(uint32_t h, uint32_t v)
{
    return (h ^ v) * 16777619u;
}

static uint32_t mix_str(uint32_t h, const char *s)
{
    while (*s) {
        h = mix(h, (unsigned char)*s++);
    }
    return h;
}

static uint32_t wp_sig(const mesh_wp_t *w)
{
    uint32_t h = mix(2166136261u, w->icon);
    h = mix(h, (uint32_t)w->tx);
    h = mix(h, (uint32_t)w->lat);
    h = mix(h, (uint32_t)w->lon);
    h = mix(h, w->expire_s);
    return mix_str(mix_str(h, w->name), w->desc);
}

static uint32_t msg_sig(const mesh_hist_t *m, uint32_t now)
{
    uint32_t h = mix(2166136261u, (uint32_t)m->state);
    h = mix(h, m->signature_verified);
    h = mix(h, m->ack_proof);
    if (m->paging) {
        h = mix(h, m->page_confirmed);
        h = mix(h, m->page_ack_state);
        h = mix(h, m->page_late);
    }
    if (m->wp_id) {
        const mesh_wp_t *w = mesh_wps_find(m->wp_id);
        h = mix(h, (w && mesh_wp_active(w, now)) ? wp_sig(w) : 1u);
    }
    if (m->reply_id) {
        h = mix(h, mesh_msgs_find(&s_open, m->reply_id) != NULL);
    }
    return h;
}

static bool tl_same(const tl_entry_t *a, const tl_entry_t *b)
{
    return a->wp == b->wp && a->id == b->id && a->from == b->from && a->when == b->when;
}

/* Active waypoints of THIS channel, oldest change first. One without a clock
 * (changed_s 0) sorts last: it is at least as new as anything we can date. */
static int wp_thread_list(uint32_t *ids, int cap)
{
    if (s_open.dm) {
        return 0;
    }
    const uint32_t now = now_s();
    int n = 0;
    for (int i = 0; i < mesh_wps_count() && n < cap; i++) {
        const mesh_wp_t *w = mesh_wps_at(i);
        if (w && w->channel == s_open.channel && mesh_wp_active(w, now)) {
            ids[n++] = w->id;
        }
    }
    for (int i = 1; i < n; i++) {                    /* insertion sort, n <= 64 */
        const uint32_t id = ids[i];
        const mesh_wp_t *a = mesh_wps_find(id);
        const uint32_t ta = a->changed_s ? a->changed_s : UINT32_MAX;
        int j = i - 1;
        while (j >= 0) {
            const mesh_wp_t *b = mesh_wps_find(ids[j]);
            const uint32_t tb = b->changed_s ? b->changed_s : UINT32_MAX;
            if (tb <= ta) {
                break;
            }
            ids[j + 1] = ids[j];
            j--;
        }
        ids[j + 1] = id;
    }
    return n;
}

static tl_entry_t wp_entry(const mesh_wp_t *w)
{
    return (tl_entry_t){
        .id = w->id, .from = w->from, .when = w->changed_s, .sig = wp_sig(w), .at = -1, .wp = true};
}

/* The whole conversation, oldest first. A reaction whose original is here is a
 * chip on that original, not an entry; a pin goes before the first message that
 * is not older than its last change, and an undated one at the very end. */
static void tl_build(void)
{
    const uint32_t now = now_s();
    uint32_t wids[MESH_WPS_MAX];
    const int wn = wp_thread_list(wids, MESH_WPS_MAX);
    const int count = mesh_msgs_count();
    int wi = 0;
    int n = 0;
    for (int i = 0; i < count && n < TL_MAX; i++) {
        const mesh_hist_t *m = mesh_msgs_at(i);
        if (m == NULL || !mesh_conv_same(&m->conv, &s_open) ||
            (m->reaction && mesh_msgs_find(&s_open, m->reply_id))) {
            continue;
        }
        for (; wi < wn && n < TL_MAX; wi++) {
            const mesh_wp_t *w = mesh_wps_find(wids[wi]);
            if (w && (!w->changed_s || w->changed_s > m->time_s)) {
                break;
            }
            if (w) {
                s_tl[n++] = wp_entry(w);
            }
        }
        if (n >= TL_MAX) {
            break;
        }
        s_tl[n++] = (tl_entry_t){.id = m->id,
            .from = m->from,
            .when = m->time_s,
            .sig = msg_sig(m, now),
            .at = (int16_t)i,
            .wp = false,
            .prof = m->conv.profile,
            .received = (m->state == MESH_MSG_RECEIVED && !m->reaction && m->sensor != MESH_SENSOR_STATE)};
    }
    for (; wi < wn && n < TL_MAX; wi++) {
        const mesh_wp_t *w = mesh_wps_find(wids[wi]);
        if (w) {
            s_tl[n++] = wp_entry(w);
        }
    }
    s_tl_n = n;

    /* A reaction changes how its original is drawn. */
    for (int i = 0; i < count; i++) {
        const mesh_hist_t *r = mesh_msgs_at(i);
        if (r == NULL || !r->reaction || !mesh_conv_same(&r->conv, &s_open)) {
            continue;
        }
        for (int k = n - 1; k >= 0; k--) {
            if (s_tl[k].wp || s_tl[k].id != r->reply_id) {
                continue;
            }
            s_tl[k].sig = mix_str(mix(s_tl[k].sig, 0x52u), r->text);
            break;
        }
    }
}

/* Draws timeline entry `ti` as a direct child of the feed, appended. */
static void tl_draw(int ti, th_item_t *it)
{
    const tl_entry_t *e = &s_tl[ti];
    lv_obj_t *row = NULL;
    /* A run: the same sender, a message just before, nothing between them. */
    s_draw_cont = false;
    if (ti > 0 && !e->wp && !s_tl[ti - 1].wp && s_tl[ti - 1].from == e->from &&
        e->when >= s_tl[ti - 1].when && e->when - s_tl[ti - 1].when < 300 &&
        !(s_div_set && tl_same(e, &s_div))) {
        const mesh_hist_t *prev = mesh_msgs_at(s_tl[ti - 1].at);
        s_draw_cont = prev != NULL && prev->wp_id == 0 && !prev->reaction;
    }
    if (e->wp) {
        const mesh_wp_t *w = mesh_wps_find(e->id);
        if (w) {
            row = wp_bubble(s_thread_root, w, NULL);
        }
    } else {
        const mesh_hist_t *m = mesh_msgs_at(e->at);
        if (m) {
            row = bubble(s_thread_root, m);
        }
    }
    if (row == NULL) {
        /* Cannot happen straight after tl_build(); an entry with no object
         * would break the one-row-per-entry bookkeeping if it did. */
        row = lv_obj_create(s_thread_root);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, LV_PCT(100), 0);
        s_made_sender = NULL;
    }
    it->e = *e;
    it->obj = row;
    it->sender = s_made_sender;
}

/* Entry `ti`, with the unread divider in front of it if it is the one, placed at
 * child position `pos` (-1 = appended). Returns how many children it added. */
static int item_place(int ti, th_item_t *it, int32_t pos)
{
    int added = 0;
    if (s_div_set && tl_same(&s_tl[ti], &s_div)) {
        /* "New messages", between two accent rules. */
        s_div_obj = box(s_thread_root);
        lv_obj_set_size(s_div_obj, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_style_pad_ver(s_div_obj, 8, LV_PART_MAIN);
        lv_obj_set_flex_flow(s_div_obj, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(s_div_obj, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(s_div_obj, 12, LV_PART_MAIN);
        for (int k = 0; k < 3; k++) {
            if (k == 1) {
                text(s_div_obj, M(M_NEWLINE), &aether_font_20, C_ACC_TXT);
                continue;
            }
            lv_obj_t *rule = box(s_div_obj);
            lv_obj_set_size(rule, 0, 2);
            lv_obj_set_flex_grow(rule, 1);
            lv_obj_set_style_bg_color(rule, lv_color_hex(C_ACC), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(rule, LV_OPA_50, LV_PART_MAIN);
        }
        if (pos >= 0) {
            lv_obj_move_to_index(s_div_obj, pos++);
        }
        added++;
    }
    /* WHICH RADIO A DIRECT CONVERSATION WENT OVER. It follows the person
     * across profiles, so where that changes is said between the bubbles:
     * an unanswered message reads differently once it is clear it went out on
     * a profile they were not on. */
    if (s_open.dm && ti > 0 && s_tl[ti].prof && s_tl[ti - 1].prof && s_tl[ti].prof != s_tl[ti - 1].prof) {
        char name[32];
        char t[64];
        if (!profile_name(s_tl[ti].prof, name, sizeof name)) {
            snprintf(name, sizeof name, "%s", M(M_PROFILE_ANOTHER));
        }
        snprintf(t, sizeof t, M(M_ON_PROFILE), name);
        lv_obj_t *l = text(s_thread_root, t, &aether_font_20, C_T3);
        lv_obj_set_width(l, LV_PCT(100));
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(l, 8, LV_PART_MAIN);
        if (pos >= 0) {
            lv_obj_move_to_index(l, pos++);
        }
        added++;
    }
    tl_draw(ti, it);
    if (pos >= 0) {
        lv_obj_move_to_index(it->obj, pos);
    }
    return added + 1;
}

static void senders_tick(lv_timer_t *t)
{
    (void)t;
    for (int k = 0; k < s_items_n; k++) {
        lv_obj_t *l = s_items[k].sender;
        if (l == NULL) {
            continue;
        }
        char want[80];
        sender_text(want, sizeof want, s_items[k].e.from, s_items[k].e.when);
        if (strcmp(lv_label_get_text(l), want) != 0) {
            lv_label_set_text(l, want);
        }
    }
}

static void head_update(void)
{
    if (s_head == NULL) {
        return;
    }
    lv_obj_set_hidden(s_head, s_tl_n == 0);
    lv_label_set_text(s_head, s_first > 0 ? M(M_LOADING_OLDER) : M(M_CONV_START));
}

/* The bottom, measured after the layout rather than asked for as LV_COORD_MAX:
 * wrapped labels that have not settled on a height leave a long thread short of
 * its end otherwise. */
static void thread_to_bottom(lv_anim_enable_t anim)
{
    lv_obj_t *feed = s_thread_root;
    if (feed == NULL) {
        return;
    }
    lv_obj_update_layout(feed);
    lv_obj_scroll_to_y(feed, lv_obj_get_scroll_y(feed) + lv_obj_get_scroll_bottom(feed), anim);
}

static bool thread_at_bottom(void)
{
    lv_obj_update_layout(s_thread_root);
    return lv_obj_get_scroll_bottom(s_thread_root) <= AT_BOTTOM_PX;
}

static th_item_t *item_find(const tl_entry_t *e)
{
    for (int k = 0; k < s_items_n; k++) {
        if (tl_same(&s_items[k].e, e)) {
            return &s_items[k];
        }
    }
    return NULL;
}

/* THE WAY BACK DOWN, the way a phone messenger has it: a round button in the
 * corner as soon as the end is more than a screen away. Its count follows the
 * persisted reading position, including messages received while reading above. */
static void thread_mark_read(void);

static void jump_update(void)
{
    if (s_jump == NULL || s_thread_root == NULL) {
        return;
    }
    const int32_t below = lv_obj_get_scroll_bottom(s_thread_root);
    if (!s_th_busy && !s_thread_waiting_history) {
        thread_mark_read();
    }
    s_jump_new = mesh_msgs_unread(&s_open);
    const bool show = s_jump_new > 0 || below > lv_obj_get_height(s_thread_root);
    lv_obj_set_hidden(s_jump, !show);
    lv_obj_set_hidden(s_jump_badge, s_jump_new == 0);
    if (s_jump_new > 0) {
        char n[16];
        snprintf(n, sizeof n, "%d", s_jump_new);
        if (strcmp(lv_label_get_text(s_jump_badge), n) != 0) {
            lv_label_set_text(s_jump_badge, n);
        }
    }
}

static void thread_render(int first);

static void jump_cb(lv_event_t *e)
{
    (void)e;
    if (s_thread_root == NULL) {
        return;
    }
    if (s_items_n > 2 * THREAD_PAGE) {
        /* Far up a long thread: start again from the newest page rather than
         * animate past, and keep, a few hundred bubbles. */
        thread_render(s_tl_n - THREAD_PAGE);
        thread_to_bottom(LV_ANIM_OFF);
    } else {
        thread_to_bottom(LV_ANIM_ON);
    }
    jump_update();
}

static const lv_point_precise_t s_chevron[] = {{0, 0}, {11, 11}, {22, 0}};

static void jump_make(void)
{
    s_jump = lv_button_create(s_thread_root);
    lv_obj_set_floating(s_jump, true);                     /* does not scroll */
    lv_obj_set_overflow_visible(s_jump, true);             /* the badge sits on its edge */
    lv_obj_set_size(s_jump, 72, 72);
    lv_obj_set_style_pad_all(s_jump, 0, LV_PART_MAIN);  /* the badge aligns to the edge */
    lv_obj_set_ext_click_area(s_jump, 8);
    lv_obj_set_style_radius(s_jump, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_jump, lv_color_hex(c_s2()), LV_PART_MAIN);
    lv_obj_set_style_border_color(s_jump, lv_color_hex(c_ln()), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_jump, 2, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(s_jump, 18, LV_PART_MAIN);
    lv_obj_set_style_shadow_color(s_jump, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_shadow_opa(s_jump, LV_OPA_60, LV_PART_MAIN);
    lv_obj_align(s_jump, LV_ALIGN_BOTTOM_RIGHT, -8, -16);
    lv_obj_add_event_cb(s_jump, jump_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *chev = lv_line_create(s_jump);
    lv_line_set_points(chev, s_chevron, 3);
    lv_obj_set_style_line_width(chev, 4, LV_PART_MAIN);
    lv_obj_set_style_line_rounded(chev, true, LV_PART_MAIN);
    lv_obj_set_style_line_color(chev, lv_color_hex(C_T1), LV_PART_MAIN);
    lv_obj_center(chev);

    s_jump_badge = lv_label_create(s_jump);
    lv_obj_set_style_text_font(s_jump_badge, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_jump_badge, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_set_style_text_align(s_jump_badge, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_jump_badge, lv_color_hex(C_ACC), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_jump_badge, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(s_jump_badge, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(s_jump_badge, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(s_jump_badge, 3, LV_PART_MAIN);
    lv_obj_set_style_min_width(s_jump_badge, 34, LV_PART_MAIN);
    lv_label_set_text(s_jump_badge, "");
    lv_obj_align(s_jump_badge, LV_ALIGN_TOP_RIGHT, 10, -14);
    lv_obj_set_hidden(s_jump_badge, true);
    lv_obj_set_hidden(s_jump, true);
}

/* Draws timeline[first..] from scratch. */
static void thread_render(int first)
{
    lv_obj_t *feed = s_thread_root;
    s_th_busy = true;
    dyn_reset(VIEW_THREAD);
    s_history_wait_label = NULL;
    lv_obj_clean(feed);
    s_div_obj = NULL;
    s_items_n = 0;

    s_head = text(feed, "", &aether_font_20, C_T3);
    lv_obj_set_width(s_head, LV_PCT(100));
    lv_obj_set_style_text_align(s_head, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(s_head, 20, LV_PART_MAIN);

    if (first > s_tl_n) {
        first = s_tl_n;
    }
    s_first = first > 0 ? first : 0;
    for (int i = s_first; i < s_tl_n; i++) {
        item_place(i, &s_items[s_items_n++], -1);
    }
    jump_make();
    head_update();
    s_th_busy = false;
}

/* Whatever was at the top of the screen, and how far down it was. */
typedef struct {
    tl_entry_t e;
    int32_t off;
    bool ok;
} th_anchor_t;

static th_anchor_t anchor_take(void)
{
    th_anchor_t a = {0};
    lv_obj_update_layout(s_thread_root);
    const int32_t top = lv_obj_get_scroll_y(s_thread_root);
    for (int k = 0; k < s_items_n; k++) {
        lv_obj_t *o = s_items[k].obj;
        if (lv_obj_get_y(o) + lv_obj_get_height(o) <= top) {
            continue;
        }
        a.e = s_items[k].e;
        a.off = lv_obj_get_y(o) - top;
        a.ok = true;
        break;
    }
    return a;
}

static void anchor_restore(const th_anchor_t *a, int32_t fallback_y)
{
    lv_obj_t *feed = s_thread_root;
    lv_obj_update_layout(feed);
    const th_item_t *it = a->ok ? item_find(&a->e) : NULL;
    lv_obj_scroll_to_y(feed, it ? lv_obj_get_y(it->obj) - a->off : fallback_y, LV_ANIM_OFF);
}

/* SEEN MEANS SEEN. The thread lives on behind the lock screen and with the
 * panel off, and its timer kept marking new messages read there: the lock
 * screen lit up with the notification and it vanished again before anybody
 * had unlocked. So "read" needs the thread on top, in the app in front, with
 * the screen on and unlocked -- and the same test tells svc_mesh not to notify
 * a conversation somebody is looking at. */
static bool thread_visible(void)
{
    return s_thread_root != NULL && os_view_depth() == s_thread_depth &&
           strcmp(os_app_current(), "meshtastic") == 0 && os_power_screen_is_on() && !os_lock_is_locked();
}

/* Tells svc_mesh when that changes. On the way out of view, anything that
 * arrived in the moment before is announced after all, quietly. */
static void thread_visibility_sync(void)
{
    const bool seen = thread_visible();
    if (seen == s_thread_seen) {
        return;
    }
    s_thread_seen = seen;
    svc_mesh_set_viewing(seen ? &s_open : NULL);
    if (!seen) {
        svc_mesh_refresh_notifications();
    }
}

/* Advance only through received rows that have reached the viewport. A tall
 * bubble is read when its bottom reaches the viewport; scrolling back cannot
 * move the persisted reading position backwards. */
static void thread_mark_read(void)
{
    if (!thread_visible() || s_th_busy || s_thread_waiting_history) {
        return;
    }
    lv_area_t viewport;
    lv_obj_get_content_coords(s_thread_root, &viewport);
    bool changed = false;
    for (int k = s_items_n - 1; k >= 0; k--) {
        const th_item_t *it = &s_items[k];
        if (!it->e.received || it->e.wp) {
            continue;
        }
        lv_area_t row;
        lv_obj_get_coords(it->obj, &row);
        if (row.y2 > viewport.y2 || row.y2 < viewport.y1) {
            continue;
        }
        changed = mesh_msgs_mark_read_through(&s_open, it->e.id, it->e.from);
        break;
    }
    if (!changed) {
        return;
    }
    svc_mesh_touch();
    char ref[24];
    char aref[28];
    conv_ref(&s_open, ref, sizeof ref);
    os_notify_drop_ref("meshtastic", ref);
    snprintf(aref, sizeof aref, "a%s", ref);         /* and an alert's notice */
    os_notify_drop_ref("meshtastic", aref);
    svc_mesh_refresh_notifications();
    rail_badge_sync(s_thread_view);
}

static void load_check(void);

/* Brings what is drawn up to date with the store, touching only what changed. */
static void thread_sync(void)
{
    lv_obj_t *feed = s_thread_root;
    if (feed == NULL) {
        return;
    }
    tl_build();

    /* Where the drawn run now starts, and whether it is still all there. */
    int f = -1;
    if (s_items_n > 0) {
        for (int i = 0; i < s_tl_n; i++) {
            if (tl_same(&s_tl[i], &s_items[0].e)) {
                f = i;
                break;
            }
        }
    }
    bool intact = s_items_n > 0 && f >= 0 && f + s_items_n <= s_tl_n;
    for (int k = 0; intact && k < s_items_n; k++) {
        intact = tl_same(&s_tl[f + k], &s_items[k].e);
    }

    const bool at_bottom = thread_at_bottom();
    const th_anchor_t anchor = anchor_take();
    const int32_t y = lv_obj_get_scroll_y(feed);

    if (!intact) {
        /* Something left the middle (a pin lapsed, a reaction found its
         * original, the store dropped its oldest): redraw the same depth. */
        int first = f >= 0 ? f : s_tl_n - (s_items_n > 0 ? s_items_n : THREAD_PAGE);
        thread_render(first);
        if (at_bottom) {
            thread_to_bottom(LV_ANIM_OFF);
        } else {
            anchor_restore(&anchor, y);
        }
        jump_update();
        load_check();
        return;
    }

    s_th_busy = true;
    s_first = f;
    bool moved = false;
    for (int k = 0; k < s_items_n; k++) {
        th_item_t *it = &s_items[k];
        if (it->e.sig == s_tl[f + k].sig) {
            continue;
        }
        lv_obj_t *old = it->obj;
        const int32_t pos = lv_obj_get_index(old);
        tl_draw(f + k, it);
        lv_obj_move_to_index(it->obj, pos);
        lv_obj_delete(old);
        moved = true;
    }
    const int was = s_items_n;
    for (int i = f + s_items_n; i < s_tl_n; i++) {
        item_place(i, &s_items[s_items_n++], -1);
    }
    const bool added = s_items_n > was;
    if (added) {
        lv_obj_move_foreground(s_jump);   /* rows appended after it would cover it */
    }
    head_update();

    if (at_bottom && added) {
        thread_to_bottom(LV_ANIM_ON);
    } else if (moved || added) {
        anchor_restore(&anchor, y);
    }
    s_th_busy = false;
    jump_update();
}

/* THE OLDER ONES COME IN ABOVE, AND WHAT IS BEING READ DOES NOT MOVE.
 *
 * The row that was first keeps the distance from the top of the screen it had:
 * the scroll grows by exactly the height inserted above it. */
static void thread_load_older(void)
{
    lv_obj_t *feed = s_thread_root;
    if (feed == NULL) {
        return;
    }
    thread_sync();                      /* the store may have moved since the tick */
    if (s_first <= 0 || s_items_n == 0) {
        head_update();
        return;
    }

    s_th_busy = true;
    lv_obj_update_layout(feed);
    lv_obj_t *anchor = s_items[0].obj;
    const int32_t off = lv_obj_get_y(anchor) - lv_obj_get_scroll_y(feed);
    const int from = s_first > THREAD_BATCH ? s_first - THREAD_BATCH : 0;
    const int add = s_first - from;
    memmove(&s_items[add], &s_items[0], (size_t)s_items_n * sizeof s_items[0]);
    int32_t pos = 1;                    /* after the head */
    for (int k = 0; k < add; k++) {
        pos += item_place(from + k, &s_items[k], pos);
    }
    s_items_n += add;
    s_first = from;
    head_update();
    lv_obj_update_layout(feed);
    lv_obj_scroll_to_y(feed, lv_obj_get_y(anchor) - off, LV_ANIM_OFF);
    s_th_busy = false;
    jump_update();
    load_check();                       /* short messages, or a fling: still near the top */
}

static void load_timer_cb(lv_timer_t *t)
{
    (void)t;
    s_load_timer = NULL;                /* one-shot: LVGL deletes it after this */
    thread_load_older();
}

/* Within a screen of the top, with more above: fetch it -- from a timer, never
 * from inside the scroll event, which arrives in the middle of a layout. */
static void load_check(void)
{
    if (s_thread_root == NULL || s_first <= 0 || s_load_timer != NULL) {
        return;
    }
    if (lv_obj_get_scroll_y(s_thread_root) >= lv_obj_get_height(s_thread_root)) {
        return;
    }
    s_load_timer = lv_timer_create(load_timer_cb, 0, NULL);
    if (s_load_timer) {
        lv_timer_set_repeat_count(s_load_timer, 1);
    }
}

static void feed_scroll_cb(lv_event_t *e)
{
    (void)e;
    if (s_th_busy) {
        return;
    }
    jump_update();
    load_check();
}

/* Opening: the newest page, widened to reach the first unread. With more unread
 * than fit on the screen it opens at the divider -- the first thing seen is the
 * first thing not read -- and the button counts what is still below. */
static void thread_open(void)
{
    lv_obj_t *feed = s_thread_root;
    s_items_n = 0;
    s_jump_new = 0;
    s_div_set = false;
    tl_build();

    const int unread = mesh_msgs_unread(&s_open);
    int div_at = -1;
    if (unread > 0) {
        int received = 0;
        for (int i = 0; i < s_tl_n; i++) {
            received += s_tl[i].received;
        }
        const int first_unread = received - unread;
        for (int i = 0, r = 0; i < s_tl_n; i++) {
            if (!s_tl[i].received) {
                continue;
            }
            if (r++ == first_unread) {
                div_at = i;
                break;
            }
        }
    }
    if (div_at >= 0) {
        s_div = s_tl[div_at];
        s_div_set = true;
    }

    int first = s_tl_n - THREAD_PAGE;
    if (div_at >= 0 && first > div_at - 1) {
        first = div_at - 1;
    }
    thread_render(first);

    lv_obj_update_layout(feed);
    const int32_t end = lv_obj_get_scroll_y(feed) + lv_obj_get_scroll_bottom(feed);
    if (s_div_obj != NULL && lv_obj_get_y(s_div_obj) < end) {
        s_th_busy = true;
        lv_obj_scroll_to_y(feed, lv_obj_get_y(s_div_obj), LV_ANIM_OFF);
        s_th_busy = false;
    } else {
        thread_to_bottom(LV_ANIM_OFF);
    }
    thread_mark_read();
    jump_update();
    load_check();
}

/* The radio task may already be restoring the card when this view is opened.
 * Do not place the read mark against an empty store: wait for that restore, then
 * build and position the thread from the complete history. */
static void thread_history_finish_wait(void)
{
    if (!s_thread_waiting_history || s_thread_root == NULL || svc_mesh_history_loading()) {
        return;
    }
    s_thread_waiting_history = false;
    if (s_history_timer) {
        lv_timer_delete(s_history_timer);
        s_history_timer = NULL;
    }
    s_history_wait_label = NULL;   /* thread_render() removes the placeholder */
    thread_open();
    thread_visibility_sync();
    rail_badge_sync(s_thread_view);
    s_thread_rev = mesh_msgs_revision();
    s_thread_wrev = mesh_wps_revision();
}

static void thread_history_wait_tick(lv_timer_t *t)
{
    (void)t;
    thread_history_finish_wait();
}

/* Redraws an open thread when the store moves under it. thread_sync() compares
 * before it touches anything, so a revision that belonged to another chat costs
 * a walk of the store and nothing on screen. */
static void thread_live_tick(lv_timer_t *t)
{
    (void)t;
    if (s_thread_root == NULL) {
        return;
    }
    thread_visibility_sync();
    compose_refresh(false);
    if (s_thread_waiting_history) {
        thread_history_finish_wait();
        return;
    }
    /* Returning from the lock screen advances only through visible rows. */
    jump_update();
    if (mesh_msgs_revision() == s_thread_rev && mesh_wps_revision() == s_thread_wrev) {
        return;
    }
    thread_sync();
    /* AFTER the sync, not before. Marking the conversation read is itself a
     * change to the store -- so recording the revision first would leave our
     * own write looking like news and walk the thread every tick, for ever. */
    s_thread_rev = mesh_msgs_revision();
    s_thread_wrev = mesh_wps_revision();
    rail_badge_sync(s_thread_view);
}

/* --- sending one as an alert ---------------------------------------------------
 *
 * A long press on Send offers it; a plain tap still sends an ordinary message.
 * It always asks first, showing the text, where it goes and who can read it,
 * and the same conversation can raise one at most every 30 seconds -- holding
 * the button is not a way to flood the mesh. */
static lv_obj_t *big_button(
    lv_obj_t *parent, const char *label, uint32_t bg, uint32_t fg, lv_event_cb_t cb, void *ud);
static void sheet_action(
    lv_obj_t *list, const char *sym, const char *label, lv_event_cb_t cb, uint32_t colour);
static void modal_cancel_cb(lv_event_t *e);

#define ALERT_SEND_GAP_S 30
static struct {
    mesh_conv_t conv;
    uint32_t at_s;
} s_alert_sent[8];
static lv_obj_t *s_alert_err;
static bool s_send_page;

static int alert_wait_s(const mesh_conv_t *c)
{
    const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000000);
    for (int i = 0; i < 8; i++) {
        if (s_alert_sent[i].at_s && mesh_conv_same(&s_alert_sent[i].conv, c) &&
            now - s_alert_sent[i].at_s < ALERT_SEND_GAP_S) {
            return (int)(ALERT_SEND_GAP_S - (now - s_alert_sent[i].at_s));
        }
    }
    return 0;
}

static void alert_sent_now(const mesh_conv_t *c)
{
    const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000000);
    int slot = 0;
    for (int i = 0; i < 8; i++) {
        if (mesh_conv_same(&s_alert_sent[i].conv, c)) {
            slot = i;
            break;
        }
        if (s_alert_sent[i].at_s < s_alert_sent[slot].at_s) {
            slot = i;
        }
    }
    s_alert_sent[slot].conv = *c;
    s_alert_sent[slot].at_s = now ? now : 1;
}

/* The alert sheet's error line: the alert limit's wait still to run. */
static void alert_wait_show(int wait)
{
    if (s_alert_err) {
        lv_label_set_text_fmt(s_alert_err, M(M_ALERT_WAIT), wait);
        lv_obj_set_hidden(s_alert_err, false);
    }
}

/* The alert sheet's error line: why the send was refused. */
static void alert_tx_error_show(svc_mesh_tx_t r)
{
    if (s_alert_err) {
        const char *fallback = r == SVC_MESH_TX_TOO_LONG ? M(M_TX_LONG) : M(M_TX_BUSY);
        lv_label_set_text(s_alert_err, tx_error_text(r, fallback));
        lv_obj_set_hidden(s_alert_err, false);
    }
}

static void alert_send_do_cb(lv_event_t *e)
{
    (void)e;
    if (!s_compose) {
        os_modal_close();
        return;
    }
    const char *t = lv_textarea_get_text(s_compose);
    const int wait = alert_wait_s(&s_open);
    if (wait > 0) {
        alert_wait_show(wait);
        return;
    }
    const svc_mesh_tx_t r =
        s_send_page ? svc_mesh_send_page(&s_open, t ? t : "") : svc_mesh_send_alert(&s_open, t ? t : "");
    if (r != SVC_MESH_TX_OK) {
        alert_tx_error_show(r);
        return;
    }
    alert_sent_now(&s_open);
    os_modal_close();
    s_alert_err = NULL;
    lv_textarea_set_text(s_compose, "");
    tx_err_set("");
    if (s_thread_root) {
        thread_sync();
        thread_to_bottom(LV_ANIM_ON);
    }
}

static void priority_confirm(bool page)
{
    if (!s_compose) {
        return;
    }
    s_send_page = page;
    char where[64];
    conv_title(&s_open, where, sizeof where);
    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
    lv_obj_set_style_pad_row(card, 16, 0);
    lv_obj_t *heading = text(card, M(page ? M_PAGE_Q : M_ALERT_Q), &aether_font_32, C_T1);
    lv_obj_set_width(heading, LV_PCT(100));
    lv_label_set_long_mode(heading, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_t *q = text(card, lv_textarea_get_text(s_compose), &aether_font_26, C_T1);
    lv_label_set_long_mode(q, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(q, LV_PCT(100));
    lv_obj_set_style_bg_color(q, lv_color_hex(c_s2()), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(q, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(q, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(q, 22, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(q, 16, LV_PART_MAIN);
    /* Where it goes, and who can read it. */
    lv_obj_t *w = box(card);
    lv_obj_set_size(w, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(w, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(w, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(w, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_row(w, 8, LV_PART_MAIN);
    glyph(w, s_open.dm ? AETHER_SYM_PERSON : AETHER_SYM_TAG, &aether_icons_20, C_T2);
    text(w, where, &aether_font_20, C_T2);
    security_chip(w, conv_security(&s_open), false);
    if (page) {
        lv_obj_t *help = text(card, M(M_PAGE_REQUIRE), &aether_font_20, C_T2);
        lv_obj_set_width(help, LV_PCT(100));
        lv_label_set_long_mode(help, LV_LABEL_LONG_MODE_WRAP);
    }
    lv_obj_t *go =
        big_button(card, M(page ? M_PAGE_SEND : M_ALERT_DO), 0x8b2c31, 0xffffff, alert_send_do_cb, NULL);
    lv_obj_set_style_bg_color(go, lv_color_hex(page ? C_ACC : C_BAD), LV_PART_MAIN);
    big_button(card, M(M_WP_CANCEL), 0x30363d, 0xe6edf3, modal_cancel_cb, NULL);
    s_alert_err = text(card, "", &aether_font_20, C_BAD);
    lv_label_set_long_mode(s_alert_err, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_alert_err, LV_PCT(100));
    lv_obj_set_hidden(s_alert_err, true);
}

static void alert_confirm_cb(lv_event_t *e)
{
    (void)e;
    priority_confirm(false);
}
static void page_send_confirm_cb(lv_event_t *e)
{
    (void)e;
    priority_confirm(true);
}

static void send_plain_cb(lv_event_t *e)
{
    (void)e;
    os_modal_close();
    send_cb(NULL);
}

/* Long press on Send: send it as it is, or as an alert. Nothing to send, no sheet. */
static void send_long_cb(lv_event_t *e)
{
    (void)e;
    if (!s_compose || lv_obj_has_state(lv_event_get_target(e), LV_STATE_DISABLED)) {
        return;
    }
    const char *t = lv_textarea_get_text(s_compose);
    if (t == NULL || t[0] == '\0') {
        return;
    }
    s_send_long = true;
    lv_obj_t *card = os_modal_open(OS_MODAL_SHEET);
    lv_obj_set_style_pad_hor(card, 24, 0);
    lv_obj_t *list = group_card(card);
    lv_obj_set_style_bg_color(list, lv_color_hex(c_s2()), LV_PART_MAIN);
    sheet_action(list, AETHER_SYM_SEND, M(M_SEND_MSG), send_plain_cb, C_T1);
    if (lv_obj_get_child_count(list) > 0) {
        hairline(list, 76);
    }
    lv_obj_t *r = lv_obj_create(list);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(r, ROW_H, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, LV_PART_MAIN);
    row_style(r);
    lv_obj_set_style_pad_column(r, 24, LV_PART_MAIN);
    lv_obj_add_event_cb(r, alert_confirm_cb, LV_EVENT_CLICKED, NULL);
    glyph(r, AETHER_SYM_WARNING, &aether_icons_28, C_BAD);
    lv_obj_t *mid = row_middle(r);
    lv_obj_set_style_pad_row(mid, 0, LV_PART_MAIN);
    text(mid, M(M_SEND_ALERT), &aether_font_26, C_BAD);
    text(mid, M(M_SEND_ALERT_SUB), &aether_font_20, C_T2);
    hairline(list, 76);
    r = lv_obj_create(list);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(r, ROW_H, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, LV_PART_MAIN);
    row_style(r);
    lv_obj_set_style_pad_column(r, 24, LV_PART_MAIN);
    if (s_open.dm) {
        lv_obj_add_event_cb(r, page_send_confirm_cb, LV_EVENT_CLICKED, NULL);
    } else {
        lv_obj_add_state(r, LV_STATE_DISABLED);
        lv_obj_set_clickable(r, false);
    }
    glyph(r, AETHER_SYM_BELL, &aether_icons_28, s_open.dm ? C_ACC_TXT : C_T3);
    mid = row_middle(r);
    lv_obj_set_style_pad_row(mid, 0, LV_PART_MAIN);
    text(mid, M(M_PAGE_SEND_OPT), &aether_font_26, s_open.dm ? C_T1 : C_T3);
    lv_obj_t *sub = text(mid, M(s_open.dm ? M_PAGE_SEND_SUB : M_PAGE_ONLY_DM), &aether_font_20, C_T2);
    lv_obj_set_width(sub, LV_PCT(100));
    lv_label_set_long_mode(sub, LV_LABEL_LONG_MODE_WRAP);
}

static void node_open(uint32_t num);
static void chan_info_open(void);

/* The header names what is open -- it used not to, anywhere -- and says who
 * can read it. Tapping it goes behind it: a channel's information, or the
 * person's node. */
static void thread_head_cb(lv_event_t *e)
{
    (void)e;
    if (s_open.dm) {
        node_open(s_open.node);
    /* A kept channel is only ever opened from its profile's view: back there,
     * where that profile's actions are. */
    } else if (conv_elsewhere(&s_open)) {
        os_view_pop();
    } else {
        chan_info_open();
    }
}

static void thread_header(lv_obj_t *body)
{
    lv_obj_t *h = lv_obj_create(body);
    lv_obj_remove_style_all(h);
    lv_obj_set_size(h, LV_PCT(100), 104);
    lv_obj_set_scrollable(h, false);
    lv_obj_add_event_cb(h, thread_head_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_set_flex_flow(h, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(h, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(h, 20, LV_PART_MAIN);
    lv_obj_set_style_border_side(h, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_border_width(h, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(h, lv_color_hex(c_ln()), LV_PART_MAIN);
    lv_obj_set_style_bg_color(h, lv_color_hex(c_s1()), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(h, LV_OPA_COVER, LV_PART_MAIN | LV_STATE_PRESSED);

    if (s_open.dm) {
        node_avatar(h, s_open.node, 64);
    } else {
        channel_avatar(h, 64);
    }
    lv_obj_t *mid = row_middle(h);
    char title[64];
    conv_title(&s_open, title, sizeof title);
    lv_obj_t *t = text(mid, title, &aether_font_26, C_T1);
    lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(t, LV_PCT(100));
    lv_obj_t *sub = box(mid);
    lv_obj_set_size(sub, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(sub, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(sub, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(sub, 8, LV_PART_MAIN);
    sec_look_t sec = conv_security(&s_open);
    char away[64];
    const char *sub_text = M(sec.label);
    if (conv_elsewhere(&s_open)) {
        /* Who can read it matters less here than that nobody can write. */
        char name[32];
        if (!profile_name(s_open.profile, name, sizeof name)) {
            snprintf(name, sizeof name, "%s", M(M_PROFILE_ANOTHER));
        }
        snprintf(away, sizeof away, M(M_ON_PROFILE_OFF), name);
        sec = (sec_look_t){AETHER_SYM_MESH, 0, C_WARN, C_WARN_DIM};
        sub_text = away;
    }
    glyph(sub, sec.sym, &aether_icons_20, sec.fg);
    lv_obj_t *sl = text(sub, sub_text, &aether_font_20, sec.fg);
    lv_label_set_long_mode(sl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(sl, 0);
    lv_obj_set_flex_grow(sl, 1);
    lv_obj_t *i = glyph(h, AETHER_SYM_INFO, &aether_icons_28, C_T2);
    lv_obj_set_style_pad_all(i, 20, LV_PART_MAIN);
}

/* A ROTATION RE-FLOWS THE BUBBLES. Their widest is a share of the feed's width,
 * worked out when they were drawn; turned on its side that figure would
 * leave long lines too narrow, or too wide the other way. Redrawn from a timer
 * -- never from inside SIZE_CHANGED -- at the same depth, kept at the bottom
 * when it was there. */
static void bub_max_update(void)
{
    s_feed_w = lv_obj_get_content_width(s_thread_root);
    s_bub_max = s_feed_w * 85 / 100;
    if (s_bub_max < 240) {
        s_bub_max = 240;
    }
}

static void reflow_timer_cb(lv_timer_t *t)
{
    (void)t;
    s_reflow_timer = NULL;
    if (s_thread_root == NULL || s_thread_waiting_history) {
        return;
    }
    const bool bottom = thread_at_bottom();
    bub_max_update();
    thread_render(s_first);
    if (bottom) {
        thread_to_bottom(LV_ANIM_OFF);
    }
    jump_update();
}

static void feed_size_cb(lv_event_t *e)
{
    (void)e;
    /* s_feed_w is 0 until thread_create() has laid the thread out once: the
     * first layout is the one that SETS the width, not a change of it. */
    if (s_thread_root == NULL || s_thread_waiting_history || s_reflow_timer != NULL || s_feed_w == 0) {
        return;
    }
    const int32_t w = lv_obj_get_content_width(s_thread_root);
    if (w == s_feed_w || w <= 0) {
        return;
    }
    s_reflow_timer = lv_timer_create(reflow_timer_cb, 0, NULL);
    if (s_reflow_timer) {
        lv_timer_set_repeat_count(s_reflow_timer, 1);
    }
}

static bool dm_heard_elsewhere(uint32_t node, char *where, size_t cap);
static void kept_switch_cb(lv_event_t *e);
static lv_obj_t *away_note(lv_obj_t *parent, const char *t);
static void switch_label(char *out, size_t cap, uint32_t id);

static void thread_create(lv_obj_t *root)
{
    if (s_open.dm) {
        svc_mesh_chat_open(s_open.node);
    }
    s_reply_id = 0;
    lv_obj_add_event_cb(root, thread_gone, LV_EVENT_DELETE, NULL);
    s_thread_view = root;
    lv_obj_t *body = frame(root, SEC_CHATS, false);
    thread_header(body);

    /* THE MESSAGES SCROLL, THE COMPOSE BAR DOES NOT.
     *
     * The view root does not scroll, so the bubbles go in their own container,
     * which takes the leftover height and scrolls vertically, and the compose
     * bar sits outside it so it stays put and stays reachable however long the
     * thread gets. */
    lv_obj_t *feed = lv_obj_create(body);
    lv_obj_set_width(feed, LV_PCT(100));
    lv_obj_set_flex_grow(feed, 1);
    lv_obj_set_style_bg_opa(feed, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(feed, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(feed, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(feed, 12, LV_PART_MAIN);
    os_corner_list_end(feed, 0);
    lv_obj_set_style_pad_row(feed, 6, LV_PART_MAIN);
    lv_obj_set_flex_flow(feed, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(feed, LV_DIR_VER);
    lv_obj_add_event_cb(feed, feed_scroll_cb, LV_EVENT_SCROLL, NULL);
    lv_obj_add_event_cb(feed, feed_size_cb, LV_EVENT_SIZE_CHANGED, NULL);
    s_thread_root = feed;
    if (svc_mesh_history_loading()) {
        s_history_wait_label = text(feed, M(M_LOADING_CHAT), &aether_font_20, C_T3);
        lv_obj_set_width(s_history_wait_label, LV_PCT(100));
        lv_obj_set_style_text_align(s_history_wait_label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(s_history_wait_label, 20, LV_PART_MAIN);
    }

    /* A DISABLED BUTTON, NOT AN EXPLANATION.
     *
     * A direct message without the other node's key is not weaker, it is
     * REFUSED -- upstream drops it as a "legacy DM" and it reaches nobody.
     * Sending one anyway and narrating the consequence is worse than not
     * offering it, so the compose bar goes unavailable and says why in one
     * line. */

    s_thread_kb_h = 0;
    os_input_set_kb_cb(thread_kb_cb);
    /* Three seconds: a name that appears is not urgent, and a timer that runs
     * more often than the screen changes is just work. */
    s_sender_timer = lv_timer_create(senders_tick, 3000, NULL);
    if (s_thread_timer == NULL) {
        s_thread_timer = lv_timer_create(thread_live_tick, 700, NULL);
    }

    /* --- writing one -----------------------------------------------------
     *
     * NOTHING LEAVES THE ANTENNA THAT SOMEBODY DID NOT ASK FOR. This is the
     * first thing in the project that transmits, and it does so only on a tap.
     * The radio gate in Settings still governs whether it may, the duty-cycle
     * budget still governs whether it can, and both say no by returning a
     * REASON -- shown above the field rather than swallowed, because a message
     * that silently did not go is worse than one that visibly did not. */
    s_tx_err = text(body, "", &aether_font_20, 0xf5d08a);
    lv_label_set_long_mode(s_tx_err, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_tx_err, LV_PCT(100));
    lv_obj_set_style_bg_color(s_tx_err, lv_color_hex(C_WARN_DIM), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_tx_err, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(s_tx_err, 20, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(s_tx_err, 20, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(s_tx_err, 12, LV_PART_MAIN);
    lv_obj_set_style_margin_bottom(s_tx_err, 8, LV_PART_MAIN);
    lv_obj_set_hidden(s_tx_err, true);

    s_reply_preview = text(body, "", &aether_font_20, C_ACC_TXT);
    lv_obj_set_width(s_reply_preview, LV_PCT(100));
    lv_label_set_long_mode(s_reply_preview, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_bg_color(s_reply_preview, lv_color_hex(C_ACC_DIM), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_reply_preview, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(s_reply_preview, 20, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(s_reply_preview, 20, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(s_reply_preview, 12, LV_PART_MAIN);
    lv_obj_set_style_margin_bottom(s_reply_preview, 8, LV_PART_MAIN);
    lv_obj_set_clickable(s_reply_preview, true);
    lv_obj_set_hidden(s_reply_preview, true);
    lv_obj_add_event_cb(s_reply_preview, reply_cancel_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *bar = box(body);
    s_compose_bar = bar;
    lv_obj_set_size(bar, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_top(bar, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(bar, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_column(bar, 16, LV_PART_MAIN);
    lv_obj_set_style_border_side(bar, LV_BORDER_SIDE_TOP, LV_PART_MAIN);
    lv_obj_set_style_border_width(bar, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(bar, lv_color_hex(c_ln()), LV_PART_MAIN);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    /* SHARE A WAYPOINT, in a direct chat only. The recipients of a private pin
     * are exactly the conversations that already exist -- a share is a message,
     * and never the way a conversation begins. */
    if (s_open.dm) {
        s_share_btn = lv_button_create(bar);
        lv_obj_set_size(s_share_btn, 88, 88);
        lv_obj_set_style_radius(s_share_btn, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_bg_color(s_share_btn, lv_color_hex(c_s1()), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(s_share_btn, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(s_share_btn, share_open_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_center(glyph(s_share_btn, AETHER_SYM_PIN, &aether_icons_28, C_T2));
    }

    s_compose = lv_textarea_create(bar);
    /* A one-line textarea is content-high, and its height is worked out from
     * the placeholder wrapped at the width it has BEFORE the row hands it the
     * leftover. Width 0 + grow + an explicit height, as the other fields do:
     * without them the placeholder wrapped one character per line and the bar
     * came out 4858 px tall, squeezing the messages to nothing. */
    lv_obj_set_width(s_compose, 0);
    lv_obj_set_flex_grow(s_compose, 1);
    lv_textarea_set_one_line(s_compose, true);
    /* NO SCROLLBAR. A one-line field scrolls sideways once the text outgrows
     * it, and LVGL drew that as a grey line across the bottom of the pill --
     * seen on V1, now and then, because it only appears while the text is
     * wider than the field. The cursor already says where the text is. */
    lv_obj_set_scrollbar_mode(s_compose, LV_SCROLLBAR_MODE_OFF);
    /* After set_one_line(), which resets the height to content. */
    lv_obj_set_height(s_compose, 88);
    lv_obj_set_style_radius(s_compose, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_compose, lv_color_hex(c_s1()), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_compose, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_compose, 2, LV_PART_MAIN | LV_STATE_FOCUSED);
    lv_obj_set_style_border_color(s_compose, lv_color_hex(C_ACC), LV_PART_MAIN | LV_STATE_FOCUSED);
    lv_obj_set_style_pad_hor(s_compose, 32, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(s_compose, 26, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_compose, lv_color_hex(C_T3), LV_PART_TEXTAREA_PLACEHOLDER);
    lv_textarea_set_placeholder_text(s_compose, M(M_COMPOSE));
    lv_textarea_set_max_length(s_compose, MESH_TEXT_MAX - 1);
    os_input_bind(s_compose);
    os_input_set_autocap(s_compose, true);
    /* ENTER SENDS. The compose field is single-line, so the accessory
     * keyboard's Enter can only ever mean "done with this message" -- and
     * without this it meant nothing at all: os_input raises LV_EVENT_READY and
     * nobody was listening, so typing a message and pressing Enter looked like
     * a dead key. The send button is still there for the drawn keyboard. */
    lv_obj_add_event_cb(s_compose, send_cb, LV_EVENT_READY, NULL);

    lv_obj_t *sb = lv_button_create(bar);
    s_send_btn = sb;
    s_compose_block = 0;
    lv_obj_add_event_cb(s_compose, compose_changed, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_set_size(sb, 88, 88);
    lv_obj_set_style_radius(sb, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(sb, lv_color_hex(C_ACC), LV_PART_MAIN);
    lv_obj_set_style_bg_color(sb, lv_color_hex(c_s1()), LV_PART_MAIN | LV_STATE_DISABLED);
    lv_obj_set_style_shadow_width(sb, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(sb, send_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(sb, send_long_cb, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_center(glyph(sb, AETHER_SYM_SEND, &aether_icons_28, 0xffffff));

    /* A DIRECT MESSAGE WITHOUT THEIR KEY CANNOT BE SENT, so it is not offered.
     *
     * Sent with the channel key, it would be DISCARDED at the far end --
     * upstream calls it a legacy DM and drops it before anyone sees it.
     * Offering a button that produces a message nobody receives is worse than
     * not offering it.
     *
     * We learn the key from their NodeInfo, so this clears itself: the request
     * below asks for one, and re-entering the thread finds it. */
    /* A KEPT CHANNEL IS READ-ONLY. Its slot on the air belongs to a channel
     * of the live profile, so the compose bar goes and the way back to the
     * profile that can carry it takes its place. */
    if (conv_elsewhere(&s_open)) {
        lv_obj_set_hidden(bar, true);
        char name[32];
        char note[192];
        char sw[64];
        if (!profile_name(s_open.profile, name, sizeof name)) {
            snprintf(name, sizeof name, "%s", M(M_PROFILE_ANOTHER));
        }
        char live[32];
        profile_name(mesh_config_profile_id(&s_cfg), live, sizeof live);
        snprintf(note, sizeof note, M(M_CH_ELSEWHERE), name, live);
        lv_obj_t *n = away_note(body, note);
        lv_obj_set_style_margin_bottom(n, 8, LV_PART_MAIN);
        if (mesh_profiles_find(s_open.profile)) {
            s_kept_open = s_open.profile;
            switch_label(sw, sizeof sw, s_open.profile);
            lv_obj_t *b = big_button(body, sw, 0x1f6feb, 0xffffff, kept_switch_cb, NULL);
            lv_obj_set_style_margin_bottom(b, 16, LV_PART_MAIN);
        }
    }

    /* A PEER LAST HEARD ON ANOTHER PROFILE may not hear this one. Said, not
     * refused: they may have moved too, and the delivery mark will tell. */
    char where[32];
    if (s_open.dm && svc_mesh_can_dm(s_open.node) && dm_heard_elsewhere(s_open.node, where, sizeof where)) {
        char who[48];
        char note[192];
        conv_title(&s_open, who, sizeof who);
        snprintf(note, sizeof note, M(M_DM_ELSEWHERE), who, where);
        lv_obj_t *n = away_note(body, note);
        lv_obj_set_style_margin_bottom(n, 8, LV_PART_MAIN);
        lv_obj_move_to_index(n, lv_obj_get_index(s_tx_err));
    }

    compose_refresh(false);
    if (s_open.dm && !svc_mesh_can_dm(s_open.node) && mesh_nodedb_messageable(s_open.node)) {
        svc_mesh_request_nodeinfo(s_open.node);
    }

    /* The bubbles last, once the compose bar and the line under it exist: where
     * the thread opens is worked out from the feed's height, and that is the
     * height left over by them. A thread that opened at its oldest message would
     * make somebody scroll past a month to read a reply. */
    lv_obj_update_layout(root);
    bub_max_update();
    s_thread_depth = os_view_depth();
    gnss_sync();
    s_thread_waiting_history = svc_mesh_history_loading();
    if (s_thread_waiting_history) {
        s_history_timer = lv_timer_create(thread_history_wait_tick, 50, NULL);
    } else {
        thread_open();
    }
    thread_visibility_sync();
    rail_badge_sync(root);      /* reflects the visible reading position */
    /* Taken after the open for the reason given in thread_live_tick(). */
    s_thread_rev = mesh_msgs_revision();
    s_thread_wrev = mesh_wps_revision();
}

static void conv_open_cb(lv_event_t *e)
{
    if (os_list_click_blocked(s_list, e)) {
        return;
    }
    const int index = (int)(intptr_t)lv_event_get_user_data(e);
    if (index < 0 || index >= s_conv_n) {
        return;
    }
    s_open = s_conv[index];
    const os_view_t v = {.on_create = thread_create};
    os_view_push(&v);
}

static void conv_delete_cb(lv_event_t *e)
{
    if (os_list_click_blocked(s_list, e)) {
        return;
    }
    const int index = (int)(intptr_t)lv_event_get_user_data(e);
    if (index < 0 || index >= s_conv_n || !s_conv[index].dm) {
        return;
    }
    const mesh_conv_t conv = s_conv[index];
    page_drop_notes(&conv);
    mesh_msgs_forget(&conv);
    mesh_nodedb_set_chat(conv.node, false);
    char ref[24];
    conv_ref(&conv, ref, sizeof ref);
    os_notify_drop_ref("meshtastic", ref);
    svc_mesh_touch();
    /* The revision watcher rebuilds after this event has finished, so the
     * swipe's own callback never continues on a deleted row. */
}

static mesh_conv_t s_alert_conv;
static void rebuild(lv_obj_t *root);

static void conv_alert_toggle_cb(lv_event_t *e)
{
    (void)e;
    svc_mesh_alert_set_muted(&s_alert_conv, !svc_mesh_alert_muted(&s_alert_conv));
    os_modal_close();
    if (s_main_root) {
        rebuild(s_main_root);
    }
}

static void conv_long_cb(lv_event_t *e)
{
    const int index = (int)(intptr_t)lv_event_get_user_data(e);
    if (index < 0 || index >= s_conv_n) {
        return;
    }
    s_alert_conv = s_conv[index];
    lv_obj_t *sheet = os_modal_open(OS_MODAL_SHEET);
    char title[64];
    conv_title(&s_alert_conv, title, sizeof title);
    lv_obj_t *t = text(sheet, title, &aether_font_32, C_T1);
    lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(t, LV_PCT(100));
    wide_button(sheet, AETHER_SYM_BELL, svc_mesh_alert_muted(&s_alert_conv) ? M(M_ALERT_ON) : M(M_ALERT_OFF),
        false, conv_alert_toggle_cb, NULL);
}

/* Preserve message line breaks, but keep the list preview to two visual lines.
 * Short previews retain their content height; DOTS marks any hidden tail. */
static lv_obj_t *conv_preview(lv_obj_t *parent, const char *t)
{
    char preview[MESH_TEXT_MAX + 96];
    size_t n = 0;
    for (const char *p = t; *p && n < sizeof preview - 1; p++) {
        /* A CRLF pair is one line break. Keep empty lines and the stored
         * message untouched; only standardise its display line endings. */
        preview[n++] = *p == '\r' ? '\n' : *p;
        if (*p == '\r' && p[1] == '\n') {
            p++;
        }
    }
    preview[n] = '\0';
    lv_obj_t *label = line(parent, preview, C_T2);
    lv_obj_set_style_text_font(label, &aether_font_20, LV_PART_MAIN);
    const int32_t spacing = lv_obj_get_style_text_line_space(label, LV_PART_MAIN);
    lv_obj_set_style_max_height(label, 2 * aether_font_20.line_height + spacing, LV_PART_MAIN);
    return label;
}

/* When, in the list: the clock today, the date before that. A list read in
 * the morning should not say 18:40 for something sent yesterday evening. */
static void list_when(char *out, size_t cap, uint32_t when_s)
{
    const uint32_t now = now_s();
    if (when_s == 0 || now == 0) {
        if (cap) {
            out[0] = '\0';
        }
        return;
    }
    const time_t a = (time_t)when_s;
    const time_t b = (time_t)now;
    struct tm ta;
    struct tm tb;
    localtime_r(&a, &ta);
    localtime_r(&b, &tb);
    if (ta.tm_year == tb.tm_year && ta.tm_yday == tb.tm_yday) {
        clock_text(out, cap, when_s);
    } else {
        snprintf(out, cap, "%02d/%02d", ta.tm_mday, ta.tm_mon + 1);
    }
}

/* One conversation, as a row of its group's card. */
static void conv_row_fill(lv_obj_t *row, const mesh_conv_t *c);

static void conv_row(lv_obj_t *card, int index)
{
    if (index < 0 || index >= s_conv_n) {
        return;
    }
    const mesh_conv_t *c = &s_conv[index];

    lv_obj_t *row;
    if (c->dm) {
        /* Swipe to delete, for a direct only: a channel is configuration and
         * is removed from its information screen. */
        row = os_swipe_row_create(card, conv_delete_cb, conv_open_cb, (void *)(intptr_t)index);
        lv_obj_set_style_bg_color(row, lv_color_hex(c_s1()), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, LV_PART_MAIN);
    } else {
        row = lv_obj_create(card);
        lv_obj_set_width(row, LV_PCT(100));
        lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_add_event_cb(row, conv_open_cb, LV_EVENT_CLICKED, (void *)(intptr_t)index);
    }
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(row, ROW_H, LV_PART_MAIN);
    row_style(row);
    lv_obj_add_event_cb(row, conv_long_cb, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)index);
    conv_row_fill(row, c);
}

/* Where a direct conversation's peer was last heard, when that is not here:
 * a message to them goes out on our profile and only reaches them on it. */
static bool dm_heard_elsewhere(uint32_t node, char *where, size_t cap)
{
    const mesh_node_t *n = mesh_nodedb_find(node);
    if (n == NULL || n->heard_profile == 0 || n->heard_profile == mesh_config_profile_id(&s_cfg)) {
        return false;
    }
    if (!profile_name(n->heard_profile, where, cap)) {
        snprintf(where, cap, "%s", M(M_PROFILE_ANOTHER));
    }
    return true;
}

/* Everything inside a conversation's row: avatar, title, time, last words. */
static void conv_row_fill(lv_obj_t *row, const mesh_conv_t *c)
{
    if (c->dm) {
        node_avatar(row, c->node, AVATAR);
    } else {
        channel_avatar(row, AVATAR);
    }
    lv_obj_t *mid = row_middle(row);

    char title[64];
    conv_title(c, title, sizeof title);
    const mesh_hist_t *m = last_in(c);
    const int unread = mesh_msgs_unread(c);

    lv_obj_t *head = box(mid);
    lv_obj_set_size(head, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(head, 12, LV_PART_MAIN);
    lv_obj_t *t = text(head, title, &aether_font_26, C_T1);
    lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_max_height(t, aether_font_26.line_height, LV_PART_MAIN);
    lv_obj_set_width(t, 0);
    lv_obj_set_flex_grow(t, 1);
    if (m) {
        char when[16];
        list_when(when, sizeof when, m->time_s);
        if (when[0]) {
            text(head, when, &aether_font_20, unread ? C_ACC_TXT : C_T3);
        }
    }

    if (!conv_elsewhere(c) && svc_mesh_alert_muted(c)) {
        lv_obj_t *muted = line(mid, M(M_ALERT_MUTED), C_T3);
        lv_obj_set_style_text_font(muted, &aether_font_20, LV_PART_MAIN);
    }
    char where[32];
    char heard[64];
    if (c->dm && dm_heard_elsewhere(c->node, where, sizeof where)) {
        snprintf(heard, sizeof heard, M(M_HEARD_ON), where);
        lv_obj_t *hl = line(mid, heard, C_WARN);
        lv_obj_set_style_text_font(hl, &aether_font_20, LV_PART_MAIN);
    }

    /* The second line: what was said, and how many of them are new. */
    lv_obj_t *r = box(mid);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(r, 8, LV_PART_MAIN);
    if (m != NULL) {
        char sub[MESH_TEXT_MAX + 96];
        if (m->from == 0) {
            /* Ours. The state is the thing worth showing, because "sent" alone
             * would be the lie the whole model exists to avoid -- and "delivered"
             * is a claim only a direct message ever earns. */
            state_label(r, m, false);
            snprintf(sub, sizeof sub, "%s", m->text);
        } else if (c->dm) {
            /* In a direct conversation the sender is the title. */
            snprintf(sub, sizeof sub, "%s", m->text);
        } else {
            /* On a channel the sender is the whole point: several nodes talk
             * and "who said that" is the first question. */
            const mesh_node_t *n = mesh_nodedb_find(m->from);
            char who[48];
            char nm[48];
            snprintf(who, sizeof who, "%s", n ? mesh_nodedb_name(n, nm, sizeof nm) : "");
            if (who[0] == '\0') {
                snprintf(who, sizeof who, "!%08x", (unsigned)m->from);
            }
            snprintf(sub, sizeof sub, "%s: %s", who, m->text);
        }
        if (m->alert) {
            /* The row keeps the ⚠ of its last message being an alert. */
            lv_obj_t *wg = glyph(r, AETHER_SYM_WARNING, &aether_icons_20, C_BAD);
            lv_obj_move_to_index(wg, 0);
        }
        lv_obj_t *pl = conv_preview(r, sub);
        lv_obj_set_width(pl, 0);
        lv_obj_set_flex_grow(pl, 1);
    } else {
        /* A channel joined and still silent says what it is instead. */
        sec_look_t sec = conv_security(c);
        glyph(r, sec.sym, &aether_icons_20, sec.fg);
        lv_obj_t *pl = line(r, M(sec.label), C_T3);
        lv_obj_set_style_text_font(pl, &aether_font_20, LV_PART_MAIN);
        lv_obj_set_width(pl, 0);
        lv_obj_set_flex_grow(pl, 1);
    }
    if (unread > 0) {
        count_badge(r, unread, false);
    }
}

/* The list's items: a heading and a card per group that has anything in it.
 * The channel heading and Add action stay above the scrolling list; the
 * directs and the kept radio profiles each have a heading of their own. */
enum {
    IT_CHANNELS,
    IT_DM_HEAD,
    IT_DMS,
    IT_KEPT_HEAD,
    IT_KEPT
};

static int conv_items(int kinds[5])
{
    int first_dm = 0;
    while (first_dm < s_conv_n && !s_conv[first_dm].dm) {
        first_dm++;
    }
    int n = 0;
    if (first_dm > 0) {
        kinds[n++] = IT_CHANNELS;
    }
    if (first_dm < s_conv_n) {
        kinds[n++] = IT_DM_HEAD;
        kinds[n++] = IT_DMS;
    }
    if (s_kept_n > 0) {
        kinds[n++] = IT_KEPT_HEAD;
        kinds[n++] = IT_KEPT;
    }
    return n;
}

static void kept_row(lv_obj_t *card, int index);

static void conv_item(lv_obj_t *parent, int index, void *user)
{
    (void)user;
    int kinds[5];
    const int n = conv_items(kinds);
    if (index < 0 || index >= n) {
        return;
    }
    int first_dm = 0;
    while (first_dm < s_conv_n && !s_conv[first_dm].dm) {
        first_dm++;
    }
    switch (kinds[index]) {
    case IT_DM_HEAD:
        section_label(parent, M(M_DIRECTS));
        return;
    case IT_KEPT_HEAD:
        section_label(parent, M(M_KEPT_PROFILES));
        return;
    case IT_KEPT: {
        lv_obj_t *card = group_card(parent);
        for (int i = 0; i < s_kept_n; i++) {
            if (i > 0) {
                hairline(card, 20 + AVATAR + 20);
            }
            kept_row(card, i);
        }
        return;
    }
    default:
        break;
    }
    const bool dm = kinds[index] == IT_DMS;
    lv_obj_t *card = group_card(parent);
    const int from = dm ? first_dm : 0;
    const int to = dm ? s_conv_n : first_dm;
    for (int i = from; i < to; i++) {
        if (i > from) {
            hairline(card, 20 + AVATAR + 20);
        }
        conv_row(card, i);
    }
}

static int conv_item_count(void)
{
    int kinds[5];
    return conv_items(kinds);
}

/* ------------------------------------------------- the kept radio profiles --
 *
 * A row per profile put aside, and behind it that profile's channels as they
 * were left: readable, not writable (nothing of theirs is on the air), with
 * the one action that makes them live again -- moving the radio back -- and
 * the one that deletes them, behind a question. */
static mesh_conv_t s_kept_convs[MESH_CHANNEL_SLOTS];
static int s_kept_conv_n;

static void kept_avatar(lv_obj_t *parent, int32_t size)
{
    lv_obj_t *a = box(parent);
    lv_obj_set_size(a, size, size);
    lv_obj_set_style_radius(a, size * 28 / 100, LV_PART_MAIN);
    lv_obj_set_style_bg_color(a, lv_color_hex(c_s2()), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(a, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_center(glyph(a, AETHER_SYM_MESH, size >= 96 ? &aether_icons_40 : &aether_icons_28, C_T3));
}

static int kept_unread(uint32_t id, const mesh_config_t *p)
{
    int n = 0;
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        if (!p->channels[i].enabled) {
            continue;
        }
        const mesh_conv_t c = {.dm = false, .channel = (uint8_t)i, .profile = id};
        n += mesh_msgs_unread(&c);
    }
    return n;
}

static void kept_summary(char *out, size_t cap, const mesh_config_t *p, uint32_t id)
{
    int ch = 0;
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        ch += mesh_profiles_channel_kept(p, i, id);
    }
    const int msgs = kept_messages(id, p);
    char a[32];
    char b[32];
    snprintf(a, sizeof a, ch == 1 ? M(M_KEPT_CH1) : M(M_KEPT_CHN), ch);
    snprintf(b, sizeof b, msgs == 1 ? M(M_KEPT_MSG1) : M(M_KEPT_MSGN), msgs);
    snprintf(out, cap, "%s \302\267 %s", a, b);
}

static void kept_create(lv_obj_t *root);

static void kept_open_cb(lv_event_t *e)
{
    if (os_list_click_blocked(s_list, e)) {
        return;
    }
    const int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= s_kept_n) {
        return;
    }
    s_kept_open = s_kept_ids[i];
    const os_view_t v = {.on_create = kept_create};
    os_view_push(&v);
}

static void kept_row(lv_obj_t *card, int index)
{
    const uint32_t id = s_kept_ids[index];
    const mesh_config_t *p = mesh_profiles_find(id);
    if (p == NULL) {
        return;
    }
    lv_obj_t *row = lv_obj_create(card);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(row, ROW_H, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    row_style(row);
    lv_obj_add_event_cb(row, kept_open_cb, LV_EVENT_CLICKED, (void *)(intptr_t)index);
    kept_avatar(row, AVATAR);
    lv_obj_t *mid = row_middle(row);
    char label[48];
    char sub[72];            /* two 31-byte counts and the separator */
    mesh_config_profile_label(p, label, sizeof label);
    lv_obj_t *t = text(mid, label, &aether_font_26, C_T2);
    lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(t, LV_PCT(100));
    kept_summary(sub, sizeof sub, p, id);
    lv_obj_t *sl = line(mid, sub, C_T3);
    lv_obj_set_style_text_font(sl, &aether_font_20, LV_PART_MAIN);
    const int unread = kept_unread(id, p);
    if (unread > 0) {
        count_badge(row, unread, false);
    }
    glyph(row, AETHER_SYM_CHEVRON, &aether_icons_28, C_T3);
}

static void kept_chan_open_cb(lv_event_t *e)
{
    const int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= s_kept_conv_n) {
        return;
    }
    s_open = s_kept_convs[i];
    const os_view_t v = {.on_create = thread_create};
    os_view_push(&v);
}

/* Moving the radio back is a save like Settings makes, so the swap is the
 * same one: this profile's channels come back, the live ones are put away. */
static bool profile_switch_to(uint32_t id)
{
    EXT_RAM_BSS_ATTR static mesh_config_t next;
    mesh_config_load(&s_cfg);
    if (!mesh_profiles_activate(id, &s_cfg, &next) || !mesh_config_save(&next)) {
        return false;
    }
    s_cfg = next;
    svc_mesh_reconfigure();
    svc_mesh_touch();
    return true;
}

static void kept_switch_cb(lv_event_t *e)
{
    (void)e;
    if (profile_switch_to(s_kept_open)) {
        lv_async_call(rail_go_async, (void *)(intptr_t)SEC_CHATS);
    }
}

static void kept_forget_do_cb(lv_event_t *e)
{
    (void)e;
    os_modal_close();
    mesh_profiles_forget(s_kept_open);
    svc_mesh_touch();
    lv_async_call(rail_go_async, (void *)(intptr_t)SEC_CHATS);
}

static void kept_forget_cb(lv_event_t *e)
{
    (void)e;
    char name[48];
    char q[160];
    profile_name(s_kept_open, name, sizeof name);
    snprintf(q, sizeof q, M(M_KEPT_FORGET_Q), name);
    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
    lv_obj_t *t = text(card, q, &aether_font_26, C_T1);
    lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(t, LV_PCT(100));
    big_button(card, M(M_KEPT_FORGET), 0x8b2c31, 0xffffff, kept_forget_do_cb, NULL);
    big_button(card, M(M_WP_CANCEL), 0x30363d, 0xe6edf3, modal_cancel_cb, NULL);
}

/* The warning that heads both the kept view and a kept channel's thread. */
static lv_obj_t *away_note(lv_obj_t *parent, const char *t)
{
    lv_obj_t *l = text(parent, t, &aether_font_20, 0xf5d08a);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_bg_color(l, lv_color_hex(C_WARN_DIM), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(l, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(l, 20, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(l, 20, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(l, 12, LV_PART_MAIN);
    return l;
}

static void switch_label(char *out, size_t cap, uint32_t id)
{
    char name[32];
    profile_name(id, name, sizeof name);
    snprintf(out, cap, M(M_KEPT_SWITCH), name);
}

static void kept_create(lv_obj_t *root)
{
    lv_obj_t *body = frame(root, SEC_CHATS, false);
    body_scrolls(body);
    lv_obj_set_style_pad_top(body, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(body, 32, LV_PART_MAIN);
    lv_obj_set_style_pad_row(body, 16, LV_PART_MAIN);
    const mesh_config_t *p = mesh_profiles_find(s_kept_open);
    if (p == NULL) {
        return;
    }
    const uint32_t id = s_kept_open;

    char label[48];
    char name[32];
    char note[192];
    mesh_config_profile_label(p, label, sizeof label);
    profile_name(id, name, sizeof name);
    lv_obj_t *head = box(body);
    lv_obj_set_size(head, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(head, 20, LV_PART_MAIN);
    kept_avatar(head, 96);
    lv_obj_t *mid = row_middle(head);
    lv_obj_t *t = text(mid, label, &aether_font_32, C_T1);
    lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(t, LV_PCT(100));
    lv_obj_t *st = line(mid, M(M_KEPT_INACTIVE), C_T2);
    lv_obj_set_style_text_font(st, &aether_font_20, LV_PART_MAIN);

    snprintf(note, sizeof note, M(M_KEPT_NOTE), name);
    away_note(body, note);

    section_label(body, M(M_CHANNELS));
    lv_obj_t *card = group_card(body);
    s_kept_conv_n = 0;
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        if (!mesh_profiles_channel_kept(p, i, id)) {
            continue;
        }
        const int k = s_kept_conv_n++;
        s_kept_convs[k] = (mesh_conv_t){.dm = false, .channel = (uint8_t)i, .profile = id};
        if (k > 0) {
            hairline(card, 20 + AVATAR + 20);
        }
        lv_obj_t *row = lv_obj_create(card);
        lv_obj_set_width(row, LV_PCT(100));
        lv_obj_set_height(row, LV_SIZE_CONTENT);
        lv_obj_set_style_min_height(row, ROW_H, LV_PART_MAIN);
        lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
        row_style(row);
        lv_obj_add_event_cb(row, kept_chan_open_cb, LV_EVENT_CLICKED, (void *)(intptr_t)k);
        conv_row_fill(row, &s_kept_convs[k]);
    }

    char sw[64];
    switch_label(sw, sizeof sw, id);
    lv_obj_t *b = big_button(body, sw, 0x1f6feb, 0xffffff, kept_switch_cb, NULL);
    lv_obj_set_style_margin_top(b, 16, LV_PART_MAIN);
    big_button(body, M(M_KEPT_FORGET), 0x0d1117, 0xff7b72, kept_forget_cb, NULL);
}

/* ------------------------------------------------------------- the nodes -- */

static uint32_t s_node;      /* which node the detail view shows */
static bool s_node_whois_asked;
static bool s_map_origin;
static bool node_back(void)
{
    return s_map_origin && app_maps_return();
}
static void return_map_cb(lv_event_t *e)
{
    (void)e;
    node_back();
}

static void show_node_map_cb(lv_event_t *e)
{
    const uint32_t num = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    const mesh_node_t *n = mesh_nodedb_find(num);
    if (n == NULL || !n->has_pos) {
        return;
    }
    app_maps_focus_mesh_node(num, n->lat / 1e7, n->lon / 1e7);
    os_app_open("maps");
}

static const char *role_name(uint8_t role)
{
    static const char *const names[] = {"CLIENT", "CLIENT_MUTE", "ROUTER", "ROUTER_CLIENT", "REPEATER",
        "TRACKER", "SENSOR", "TAK", "CLIENT_HIDDEN", "LOST_AND_FOUND", "TAK_TRACKER", "ROUTER_LATE",
        "CLIENT_BASE"};
    return role < sizeof names / sizeof names[0] ? names[role] : NULL;
}

static void node_detail_create(lv_obj_t *root);

/* THE WAY INTO A DIRECT MESSAGE, which the app did not have.
 *
 * Conversations, threads and the direct-message warnings were all built, and
 * the only way to reach a direct thread was for somebody to message US first.
 * A node detail is where a person already is when they decide to write to
 * someone, so it is where the button belongs. */

static void dm_cb(lv_event_t *e);
static void trace_card_create(lv_obj_t *parent, uint32_t target);

/* --- long press on a message -------------------------------------------
 * Reply and react belong on every message, including our own. Channel messages
 * also offer the sender's node detail and a keyed direct message. */
static uint32_t s_press_node;
static uint32_t s_press_msg_id;

static void press_reply_cb(lv_event_t *e)
{
    (void)e;
    os_modal_close();
    s_reply_id = s_press_msg_id;
    reply_preview_update();
}

/* A view, rather than a tall sheet: the keyboard's generated catalogue can
 * grow and this picker calculates its capacity from the available canvas. */
static lv_obj_t *s_react_root;
static lv_obj_t *s_react_error, *s_react_quote;
static mesh_conv_t s_react_conv;
static uint32_t s_react_msg_id;
static unsigned s_react_first, s_react_capacity, s_react_anchor;
static int32_t s_react_width, s_react_height;
static void react_build(lv_obj_t *view);

static void press_reaction_send_cb(lv_event_t *e)
{
    const char *text = lv_event_get_user_data(e);
    const svc_mesh_tx_t r = svc_mesh_send_text_ref(&s_react_conv, text, s_react_msg_id, true);
    if (r == SVC_MESH_TX_OK) {
        os_view_pop();
        return;
    }
    if (s_react_error) {
        lv_label_set_text(s_react_error, tx_error_text(r, M(M_TX_BUSY)));
        lv_obj_set_hidden(s_react_error, false);
        if (s_react_quote && s_react_width > s_react_height) {
            lv_obj_set_hidden(s_react_quote, true);
        }
    }
}

static void react_page_cb(lv_event_t *e)
{
    const bool next = (bool)(uintptr_t)lv_event_get_user_data(e);
    if (next && s_react_first + s_react_capacity < aether_emoji_catalog_len) {
        s_react_anchor = s_react_first + s_react_capacity;
    } else if (!next && s_react_first >= s_react_capacity) {
        s_react_anchor = s_react_first - s_react_capacity;
    }
    if (s_react_root) {
        react_build(s_react_root);
    }
}

static lv_obj_t *react_plain(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_clickable(o, false);
    return o;
}

static void react_build(lv_obj_t *view)
{
    s_react_error = s_react_quote = NULL;
    lv_obj_clean(view);
    const bool wide = screen_wide();
    lv_obj_t *root = frame(view, SEC_CHATS, false);
    /* Sideways the rail and the shell's corner inset take 152 px of the width;
     * at 32 px a side the TFT fits seven 96 px columns instead of eight. */
    const int32_t pad_h = wide ? 16 : 32;
    const int32_t pad_v = wide ? 16 : 32;
    lv_obj_set_style_pad_hor(root, pad_h, 0);
    lv_obj_set_style_pad_ver(root, pad_v, 0);
    lv_obj_set_style_pad_row(root, 16, 0);
    lv_obj_update_layout(view);
    s_react_width = lv_obj_get_width(view);
    s_react_height = lv_obj_get_height(view);
    /* Worked out from the VIEW, which is sized even when this runs from its
     * own SIZE_CHANGED after a rotation; the body inside it is not laid out
     * yet then, and measuring it gave a grid of one. */
    const int32_t width = lv_obj_get_content_width(view) - (wide ? RAIL_W : 0) - 2 * pad_h;
    const int32_t height = lv_obj_get_content_height(view) - 2 * pad_v;
    unsigned cols = (width + 16) / (OS_ROW_MIN + 16);
    if (cols > (wide ? 8 : 4)) {
        cols = wide ? 8 : 4;
    }
    if (!cols) {
        cols = 1;
    }
    /* Landscape swaps the quote for a send error, keeping two grid rows on
     * the smaller panel even when the error wraps onto a second line. */
    int rows = (height - 40 - 50 - OS_ROW_MIN - 48 + 16) / (OS_ROW_MIN + 16);
    if (rows > (wide ? 2 : 5)) {
        rows = wide ? 2 : 5;
    }
    if (rows < 1) {
        rows = 1;
    }
    s_react_capacity = cols * (unsigned)rows;
    if (s_react_anchor >= aether_emoji_catalog_len) {
        s_react_anchor = 0;
    }
    s_react_first = s_react_anchor / s_react_capacity * s_react_capacity;

    text(root, M(M_REACT), &aether_font_32, C_T1);
    lv_obj_t *quote = s_react_quote = text(root, "", &aether_font_26, C_T2);
    lv_obj_set_width(quote, LV_PCT(100));
    lv_label_set_long_mode(quote, LV_LABEL_LONG_MODE_DOTS);
    const mesh_hist_t *msg = mesh_msgs_find(&s_react_conv, s_react_msg_id);
    char name[48];
    const mesh_node_t *node = msg ? mesh_nodedb_find(msg->from) : NULL;
    const char *who;
    if (msg && msg->from == 0) {
        who = M(M_YOU);
    } else if (node) {
        who = mesh_nodedb_name(node, name, sizeof name);
    } else {
        who = M(M_ACTIONS);
    }
    lv_label_set_text_fmt(quote, "%s: %s", who, msg ? msg->text : "");

    s_react_error = text(root, "", &aether_font_20, C_BAD);
    lv_obj_set_width(s_react_error, LV_PCT(100));
    lv_label_set_text(s_react_error, "");
    lv_obj_set_hidden(s_react_error, true);

    lv_obj_t *grid = react_plain(root);
    lv_obj_set_size(grid, LV_PCT(100), rows * (OS_ROW_MIN + 16) - 16);
    lv_obj_set_style_pad_hor(grid, (width - (int32_t)(cols * (OS_ROW_MIN + 16) - 16)) / 2, 0);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(grid, 16, 0);
    lv_obj_set_style_pad_column(grid, 16, 0);
    for (unsigned i = 0; i < s_react_capacity && s_react_first + i < aether_emoji_catalog_len; i++) {
        const char *text = aether_emoji_catalog[s_react_first + i];
        lv_obj_t *b = lv_button_create(grid);
        lv_obj_set_size(b, OS_ROW_MIN, OS_ROW_MIN);
        lv_obj_set_style_bg_color(b, lv_color_hex(c_s1()), 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(c_s2()), LV_STATE_PRESSED);
        lv_obj_set_style_radius(b, 24, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_add_event_cb(b, press_reaction_send_cb, LV_EVENT_CLICKED, (void *)text);
        lv_obj_t *l = lv_label_create(b);
        lv_obj_set_style_text_font(l, emoji_font_key(), 0);
        lv_label_set_text(l, text);
        lv_obj_center(l);
        lv_obj_update_layout(l);
        lv_obj_set_style_transform_pivot_x(l, lv_obj_get_width(l) / 2, 0);
        lv_obj_set_style_transform_pivot_y(l, lv_obj_get_height(l) / 2, 0);
        lv_obj_set_style_transform_scale(l, 448, 0);
    }
    lv_obj_t *footer = react_plain(root);
    lv_obj_set_size(footer, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_flex_flow(footer, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(footer, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    for (unsigned i = 0; i < 3; i++) {
        if (i == 1) {
            lv_obj_t *page = lv_label_create(footer);
            lv_obj_set_style_text_font(page, &aether_font_26, 0);
            lv_label_set_text_fmt(page, "%u / %u", s_react_first / s_react_capacity + 1,
                (aether_emoji_catalog_len + s_react_capacity - 1) / s_react_capacity);
            continue;
        }
        const bool next = i == 2;
        lv_obj_t *b = lv_button_create(footer);
        lv_obj_set_size(b, OS_ROW_MIN, OS_ROW_MIN);
        lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(C_ACC), 0);
        /* Disabled reads as disabled: the surface, not a paler accent. */
        lv_obj_set_style_bg_color(b, lv_color_hex(c_s1()), LV_STATE_DISABLED);
        lv_obj_set_style_text_color(b, lv_color_hex(C_T3), LV_STATE_DISABLED);
        lv_obj_add_event_cb(b, react_page_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)next);
        if (next ? s_react_first + s_react_capacity >= aether_emoji_catalog_len : !s_react_first) {
            lv_obj_add_state(b, LV_STATE_DISABLED);
        }
        lv_obj_t *l = lv_label_create(b);
        lv_obj_set_style_text_font(l, &aether_font_26, 0);
        lv_label_set_text(l, next ? LV_SYMBOL_RIGHT : LV_SYMBOL_LEFT);
        lv_obj_center(l);
    }
}

static void react_resize(lv_event_t *e)
{
    lv_obj_t *root = lv_event_get_target(e);
    if (lv_obj_get_width(root) != s_react_width || lv_obj_get_height(root) != s_react_height) {
        react_build(root);
    }
}

static void react_create(lv_obj_t *root)
{
    s_react_root = root;
    react_build(root);
    lv_obj_add_event_cb(root, react_resize, LV_EVENT_SIZE_CHANGED, NULL);
}
static void react_destroy(void)
{
    s_react_root = s_react_error = s_react_quote = NULL;
}

static void press_react_cb(lv_event_t *e)
{
    (void)e;
    os_modal_close();
    s_react_conv = s_open;
    s_react_msg_id = s_press_msg_id;
    s_react_first = s_react_anchor = 0;
    const os_view_t view = {.on_create = react_create, .on_destroy = react_destroy};
    os_view_push(&view);
}

static void press_info_cb(lv_event_t *e)
{
    (void)e;
    os_modal_close();
    node_open(s_press_node);
}

static void press_dm_cb(lv_event_t *e)
{
    (void)e;
    os_modal_close();
    s_node = s_press_node;
    if (svc_mesh_can_dm(s_node)) {
        dm_cb(NULL);
    }
}

/* --- what a tap on a message offers ------------------------------------------
 *
 * A sheet, not a menu of four grey slabs. The reactions people actually send
 * go across the top -- one tap, no second screen -- with "+" for the whole
 * catalogue; below it the actions, each with its glyph. Our own message that
 * the mesh never confirmed says so first and offers to send it again. */
static const char *const QUICK_REACT[] = {"👍", "✅", "❤", "😂", "❓"};
static lv_obj_t *s_sheet_err;

static void sheet_react_cb(lv_event_t *e)
{
    const char *t = lv_event_get_user_data(e);
    const svc_mesh_tx_t r = svc_mesh_send_text_ref(&s_open, t, s_press_msg_id, true);
    if (r == SVC_MESH_TX_OK) {
        os_modal_close();
        if (s_thread_root) {
            thread_sync();
        }
        return;
    }
    if (s_sheet_err) {
        lv_label_set_text(s_sheet_err, tx_error_text(r, M(M_TX_BUSY)));
        lv_obj_set_hidden(s_sheet_err, false);
    }
}

static void press_copy_cb(lv_event_t *e)
{
    (void)e;
    const mesh_hist_t *m = mesh_msgs_find(&s_open, s_press_msg_id);
    if (m) {
        os_clipboard_set(m->text);
    }
    os_modal_close();
}

/* SEND AGAIN, as a new message. The one that failed stays where it was, marked:
 * rewriting it would make the thread say something happened that did not. */
static void press_resend_cb(lv_event_t *e)
{
    (void)e;
    const mesh_hist_t *m = mesh_msgs_find(&s_open, s_press_msg_id);
    if (m == NULL) {
        os_modal_close();
        return;
    }
    char t[MESH_TEXT_MAX];
    snprintf(t, sizeof t, "%s", m->text);
    const uint32_t reply = m->reply_id;
    const bool paging = m->paging;
    const bool alert = m->alert;
    os_modal_close();
    svc_mesh_tx_t r;
    if (paging) {
        r = svc_mesh_send_page(&s_open, t);
    } else if (alert) {
        r = svc_mesh_send_alert(&s_open, t);
    } else {
        r = svc_mesh_send_text_ref(&s_open, t, reply, false);
    }
    if (r != SVC_MESH_TX_OK) {
        tx_err_set(tx_error_text(r, M(M_TX_BUSY)));
        return;
    }
    tx_err_set("");
    if (s_thread_root) {
        thread_sync();
        thread_to_bottom(LV_ANIM_ON);
    }
}

static void msg_details_create(lv_obj_t *root);
static void press_details_cb(lv_event_t *e)
{
    (void)e;
    os_modal_close();
    const os_view_t v = {.on_create = msg_details_create};
    os_view_push(&v);
}

static void sheet_action(
    lv_obj_t *list, const char *sym, const char *label, lv_event_cb_t cb, uint32_t colour)
{
    if (lv_obj_get_child_count(list) > 0) {
        hairline(list, 76);
    }
    lv_obj_t *r = lv_obj_create(list);
    lv_obj_set_size(r, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, LV_PART_MAIN);
    row_style(r);
    lv_obj_set_style_pad_ver(r, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(r, 20, LV_PART_MAIN);
    lv_obj_set_style_pad_column(r, 24, LV_PART_MAIN);
    lv_obj_add_event_cb(r, cb, LV_EVENT_CLICKED, NULL);
    glyph(r, sym, &aether_icons_28, colour == C_T1 ? C_T2 : colour);
    lv_obj_t *l = text(r, label, &aether_font_26, colour);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(l, 0);
    lv_obj_set_flex_grow(l, 1);
}

/* Two columns of actions on a wide screen, one on a tall one. */
static void press_options_layout(lv_event_t *e)
{
    lv_obj_t *card = lv_event_get_target(e);
    lv_obj_t *actions = lv_event_get_user_data(e);
    const bool wide = screen_wide();
    lv_obj_set_style_max_height(card, lv_display_get_vertical_resolution(NULL) - OS_STATUSBAR_H, 0);
    const int32_t width = lv_obj_get_content_width(actions);
    lv_obj_set_flex_flow(actions, wide ? LV_FLEX_FLOW_ROW_WRAP : LV_FLEX_FLOW_COLUMN);
    for (uint32_t i = 0; i < lv_obj_get_child_count(actions); i++) {
        lv_obj_t *c = lv_obj_get_child(actions, i);
        const bool rule = lv_obj_get_height(c) <= 2;
        /* Sideways the hairlines would cut across both columns: hidden. */
        if (rule) {
            lv_obj_set_hidden(c, wide);
            continue;
        }
        lv_obj_set_width(c, wide ? width / 2 : width);
    }
}

static void bubble_long_cb(lv_event_t *e)
{
    const uint32_t id = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    const mesh_hist_t *message = mesh_msgs_find(&s_open, id);
    if (!message || message->reaction) {
        return;
    }
    s_press_node = message->from;
    s_press_msg_id = id;
    const bool mine = s_press_node == 0;

    lv_obj_t *card = os_modal_open(OS_MODAL_SHEET);
    lv_obj_set_style_pad_row(card, 16, 0);
    lv_obj_set_style_pad_hor(card, 24, 0);

    /* Which message: who said it and how it starts, one line. */
    char nm[48];
    char who[64];
    char quote[MESH_TEXT_MAX + 72];
    const mesh_node_t *n = mesh_nodedb_find(s_press_node);
    if (mine) {
        snprintf(who, sizeof who, "%s", M(M_YOU));
    } else if (n != NULL) {
        snprintf(who, sizeof who, "%s", mesh_nodedb_name(n, nm, sizeof nm));
    } else {
        snprintf(who, sizeof who, "!%08x", (unsigned)s_press_node);
    }
    snprintf(quote, sizeof quote, "%s: %s", who, message->text);
    lv_obj_t *q = line(card, quote, C_T2);
    lv_obj_set_style_text_font(q, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(q, 8, LV_PART_MAIN);

    if (mine && message->state == MESH_MSG_UNACKED) {
        char t[96];
        snprintf(t, sizeof t, M(M_UNACKED), (int)(message->tries ? message->tries : 1));
        lv_obj_t *w = box(card);
        lv_obj_set_size(w, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_style_bg_color(w, lv_color_hex(C_BAD_DIM), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(w, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_radius(w, 20, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(w, 20, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(w, 14, LV_PART_MAIN);
        lv_obj_set_style_pad_column(w, 14, LV_PART_MAIN);
        lv_obj_set_flex_flow(w, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(w, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        glyph(w, AETHER_SYM_WARNING, &aether_icons_28, C_BAD);
        lv_obj_t *wl = text(w, t, &aether_font_20, 0xffb3b0);
        lv_label_set_long_mode(wl, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(wl, 0);
        lv_obj_set_flex_grow(wl, 1);
    }

    /* The reactions, across. 64 px drawn, 88 reached. */
    lv_obj_t *qr = box(card);
    lv_obj_set_size(qr, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(qr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(qr, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    for (unsigned i = 0; i <= sizeof QUICK_REACT / sizeof QUICK_REACT[0]; i++) {
        const bool more = i == sizeof QUICK_REACT / sizeof QUICK_REACT[0];
        lv_obj_t *b = lv_button_create(qr);
        lv_obj_set_size(b, 64, 64);
        lv_obj_set_ext_click_area(b, 12);
        lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(c_s2()), 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(C_ACC_DIM), LV_STATE_PRESSED);
        lv_obj_set_style_pad_all(b, 0, 0);
        if (more) {
            lv_obj_add_event_cb(b, press_react_cb, LV_EVENT_CLICKED, NULL);
            lv_obj_center(glyph(b, AETHER_SYM_ADD, &aether_icons_28, C_T1));
            continue;
        }
        lv_obj_add_event_cb(b, sheet_react_cb, LV_EVENT_CLICKED, (void *)QUICK_REACT[i]);
        lv_obj_t *l = lv_label_create(b);
        lv_obj_set_style_text_font(l, emoji_font_key(), 0);
        lv_label_set_text(l, QUICK_REACT[i]);
        lv_obj_center(l);
    }
    s_sheet_err = text(card, "", &aether_font_20, C_BAD);
    lv_obj_set_width(s_sheet_err, LV_PCT(100));
    lv_label_set_long_mode(s_sheet_err, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_hidden(s_sheet_err, true);

    lv_obj_t *actions = group_card(card);
    lv_obj_set_style_bg_color(actions, lv_color_hex(c_s2()), LV_PART_MAIN);
    if (mine && (message->state == MESH_MSG_UNACKED ||
                    (message->paging && message->page_late && !message->page_confirmed))) {
        sheet_action(actions, AETHER_SYM_REFRESH, M(M_RESEND), press_resend_cb, C_T1);
    }
    sheet_action(actions, AETHER_SYM_REPLY, M(M_REPLY), press_reply_cb, C_T1);
    sheet_action(actions, AETHER_SYM_COPY, M(M_COPY), press_copy_cb, C_T1);
    if (!mine && !s_open.dm && svc_mesh_can_dm(s_press_node)) {
        sheet_action(actions, AETHER_SYM_MESH, M(M_DMTO), press_dm_cb, C_T1);
    }
    if (!mine && mesh_nodedb_find(s_press_node)) {
        sheet_action(actions, AETHER_SYM_PERSON, M(M_NODEINFO), press_info_cb, C_T1);
    }
    sheet_action(actions, AETHER_SYM_INFO, M(M_MSG_DETAILS), press_details_cb, C_T1);

    lv_obj_add_event_cb(card, press_options_layout, LV_EVENT_SIZE_CHANGED, actions);
    lv_obj_update_layout(card);
    lv_obj_send_event(card, LV_EVENT_SIZE_CHANGED, NULL);
}

/* --- the message, in full ---------------------------------------------------- */

static void when_full(char *out, size_t cap, uint32_t when_s)
{
    if (when_s == 0) {
        snprintf(out, cap, "—");
        return;
    }
    const time_t t = (time_t)when_s;
    struct tm tm;
    localtime_r(&t, &tm);
    char clock[16];
    clock_text(clock, sizeof clock, when_s);
    snprintf(
        out, cap, "%02d/%02d/%04d %s:%02d", tm.tm_mday, tm.tm_mon + 1, tm.tm_year + 1900, clock, tm.tm_sec);
}

static void msg_details_create(lv_obj_t *root)
{
    lv_obj_t *body = frame(root, SEC_CHATS, false);
    body_scrolls(body);
    lv_obj_set_style_pad_row(body, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(body, 32, LV_PART_MAIN);
    view_title(body, M(M_MSG_DETAILS));
    const mesh_hist_t *m = mesh_msgs_find(&s_open, s_press_msg_id);
    if (m == NULL) {
        empty(body, M(M_NOMSG), M(M_QUIET));
        return;
    }
    const bool mine = m->from == 0;

    /* The message as it was, whole. */
    lv_obj_t *q = box(body);
    lv_obj_set_size(q, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(q, lv_color_hex(mine ? C_MINE : c_s2()), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(q, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(q, 28, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(q, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(q, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_row(q, 4, LV_PART_MAIN);
    lv_obj_set_flex_flow(q, LV_FLEX_FLOW_COLUMN);
    char who[64];
    node_label(m->from, who, sizeof who);
    text(q, who, &aether_font_20, mine ? C_MINE_TXT : node_colour(m->from));
    lv_obj_t *t = text(q, m->text, &aether_font_26, mine ? 0xffffff : C_T1);
    lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(t, LV_PCT(100));

    lv_obj_t *c = group_card(body);
    char v[96];
    when_full(v, sizeof v, m->time_s);
    kv_row(c, mine ? M(M_SENT) : M(M_RECEIVED), v, C_T1);
    conv_title(&m->conv, v, sizeof v);
    kv_row(c, m->conv.dm ? M(M_CONVERSATION) : M(M_WP_CHANNEL), v, C_T1);
    sec_look_t sec = conv_security(&m->conv);
    kv_row(c, M(M_SECURITY), M(sec.label), sec.fg);
    if (!mine) {
        kv_row(c, N(N_SIGNATURES), N(m->signature_verified ? N_SIGNATURE_VERIFIED : N_SIGNATURE_UNVERIFIED),
            m->signature_verified ? C_OK : C_T2);
    }
    if (mine && m->conv.dm && m->state == MESH_MSG_DELIVERED) {
        int proof_label;
        if (m->ack_proof == MESH_ACK_VALID) {
            proof_label = N_PROOF_VALID;
        } else if (m->ack_proof == MESH_ACK_INVALID) {
            proof_label = N_PROOF_INVALID;
        } else {
            proof_label = N_PROOF_ABSENT;
        }
        uint32_t proof_color;
        if (m->ack_proof == MESH_ACK_VALID) {
            proof_color = C_OK;
        } else if (m->ack_proof == MESH_ACK_INVALID) {
            proof_color = C_BAD;
        } else {
            proof_color = C_T2;
        }
        kv_row(c, N(N_DELIVERY_PROOF), N(proof_label), proof_color);
    }
    if (!mine && m->hops >= 0) {
        hops_text(v, sizeof v, m->hops);
        kv_row(c, M(M_HOPS_LBL), v, C_T1);
    }
    if (mine) {
        const char *st;
        if (m->state == MESH_MSG_SENDING) {
            st = M(M_ST_SENDING);
        } else if (m->state == MESH_MSG_DELIVERED) {
            if (m->conv.dm) {
                st = M(M_ST_DELIVERED);
            } else {
                st = M(M_SENT);
            }
        } else {
            st = M(M_ST_FAILED);
        }
        kv_row(c, M(M_STATE), st, m->state == MESH_MSG_UNACKED ? C_BAD : C_T1);
        if (m->tries) {
            snprintf(v, sizeof v, "%u", (unsigned)m->tries);
            kv_row(c, M(M_ATTEMPTS), v, C_T1);
        }
    }
    snprintf(v, sizeof v, "0x%08x", (unsigned)m->id);
    kv_row(c, M(M_PACKET_ID), v, C_T2);
}

/* --- a channel, behind its thread's header ------------------------------------
 *
 * What the channel is and who can read it, and the three things somebody does
 * with one: silence it, hand it to someone, change it. Clearing its history is
 * last and red, behind a question. */
static uint8_t s_info_ch;

static void chan_alert_cb(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    const mesh_conv_t c = {.dm = false, .channel = s_info_ch};
    svc_mesh_alert_set_muted(&c, !lv_obj_has_state(sw, LV_STATE_CHECKED));
}

/* The link carries THIS channel alone, in "add" mode: joining it does not
 * hand over our radio settings or any other channel's key. */
static void chan_share_cb(lv_event_t *e)
{
    (void)e;
    EXT_RAM_BSS_ATTR static mesh_config_t one;
    one = s_cfg;
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        one.channels[i].enabled = (i == s_info_ch);
    }
    char url[MESH_URL_MAX];
    if (mesh_url_encode(&one, true, url, sizeof url) == 0) {
        return;
    }
    char name[48];
    const mesh_conv_t c = {.dm = false, .channel = s_info_ch};
    conv_title(&c, name, sizeof name);
    os_codeview_show(url, M(M_CH_SHARE), name);
}

static void chan_settings_cb(lv_event_t *e)
{
    (void)e;
    os_app_open("settings");
    if (strcmp(os_app_current(), "settings") == 0) {
        app_settings_open_section("Meshtastic");
    }
}

static void chan_clear_do_cb(lv_event_t *e)
{
    (void)e;
    os_modal_close();
    const mesh_conv_t c = {.dm = false, .channel = s_info_ch};
    mesh_msgs_forget(&c);
    char ref[24];
    conv_ref(&c, ref, sizeof ref);
    os_notify_drop_ref("meshtastic", ref);
    svc_mesh_touch();
    lv_async_call(rail_go_async, (void *)(intptr_t)SEC_CHATS);
}

static void modal_cancel_cb(lv_event_t *e)
{
    (void)e;
    os_modal_close();
}

static void chan_clear_cb(lv_event_t *e)
{
    (void)e;
    char name[48];
    char q[128];
    const mesh_conv_t c = {.dm = false, .channel = s_info_ch};
    conv_title(&c, name, sizeof name);
    snprintf(q, sizeof q, M(M_CH_CLEAR_Q), name);
    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
    lv_obj_t *t = text(card, q, &aether_font_26, C_T1);
    lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(t, LV_PCT(100));
    big_button(card, M(M_CH_CLEAR_DO), 0x8b2c31, 0xffffff, chan_clear_do_cb, NULL);
    big_button(card, M(M_WP_CANCEL), 0x30363d, 0xe6edf3, modal_cancel_cb, NULL);
}

/* REMOVING THE CHANNEL, behind a question that names it and says what goes
 * with it. svc_mesh_channel_remove() is the same call Settings makes. The
 * primary channel never offers it: without slot 0 the node has no channel. */
static lv_obj_t *s_remove_err;

static void chan_remove_do_cb(lv_event_t *e)
{
    (void)e;
    if (!svc_mesh_channel_remove(s_info_ch)) {
        if (s_remove_err) {
            lv_label_set_text(s_remove_err, M(M_CH_REMOVE_ERR));
            lv_obj_set_hidden(s_remove_err, false);
        }
        return;
    }
    s_remove_err = NULL;
    os_modal_close();
    lv_async_call(rail_go_async, (void *)(intptr_t)SEC_CHATS);
}

static void chan_remove_cb(lv_event_t *e)
{
    (void)e;
    if (s_info_ch == 0) {
        return;
    }
    char name[48];
    char t[96];
    const mesh_conv_t c = {.dm = false, .channel = s_info_ch};
    conv_title(&c, name, sizeof name);
    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
    text(card, M(M_CH_REMOVE), &aether_font_32, C_T1);
    snprintf(t, sizeof t, M(M_CH_REMOVE_NAMED), name);
    big_button(card, t, 0x8b2c31, 0xffffff, chan_remove_do_cb, NULL);
    big_button(card, M(M_WP_CANCEL), 0x30363d, 0xe6edf3, modal_cancel_cb, NULL);
    s_remove_err = text(card, "", &aether_font_20, C_BAD);
    lv_label_set_long_mode(s_remove_err, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_remove_err, LV_PCT(100));
    lv_obj_set_hidden(s_remove_err, true);
}

static lv_obj_t *info_row(
    lv_obj_t *card, const char *sym, const char *label, const char *sub, uint32_t colour, lv_event_cb_t cb)
{
    if (lv_obj_get_child_count(card) > 0) {
        hairline(card, 76);
    }
    lv_obj_t *r = lv_obj_create(card);
    /* Flex packs content-height tracks at the top, even with a minimum
     * height. Give this single-line/two-line row its actual touch height so
     * icons, text and trailing controls share the row's vertical centre. */
    lv_obj_set_size(r, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_min_height(r, OS_ROW_MIN, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, LV_PART_MAIN);
    row_style(r);
    lv_obj_set_style_pad_column(r, 24, LV_PART_MAIN);
    if (cb) {
        lv_obj_add_event_cb(r, cb, LV_EVENT_CLICKED, NULL);
    } else {
        lv_obj_set_clickable(r, false);
    }
    glyph(r, sym, &aether_icons_28, colour == C_T1 ? C_T2 : colour);
    lv_obj_t *mid = row_middle(r);
    lv_obj_set_style_pad_row(mid, 0, LV_PART_MAIN);
    lv_obj_t *l = text(mid, label, &aether_font_26, colour);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(l, LV_PCT(100));
    if (sub) {
        lv_obj_t *s2 = text(mid, sub, &aether_font_20, C_T2);
        lv_label_set_long_mode(s2, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_width(s2, LV_PCT(100));
    }
    if (cb && colour == C_T1) {
        glyph(r, AETHER_SYM_CHEVRON, &aether_icons_28, C_T3);
    }
    return r;
}

static void chan_aead_cb(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_target(e);
    lv_obj_t *error = lv_event_get_user_data(e);
    mesh_config_t next;
    mesh_config_load(&next);
    const bool previous = next.channels[s_info_ch].use_aead;
    next.channels[s_info_ch].use_aead = lv_obj_has_state(sw, LV_STATE_CHECKED);
    if (!mesh_channel_prepare(&next.channels[s_info_ch]) || !mesh_config_save(&next)) {
        if (previous) {
            lv_obj_add_state(sw, LV_STATE_CHECKED);
        } else {
            lv_obj_remove_state(sw, LV_STATE_CHECKED);
        }
        lv_label_set_text(error, N(N_CHAN_SAVE_ERROR));
        lv_obj_set_hidden(error, false);
        return;
    }
    s_cfg = next;
    lv_obj_set_hidden(error, true);
    svc_mesh_reconfigure();
}

static void chan_info_create(lv_obj_t *root)
{
    lv_obj_t *body = frame(root, SEC_CHATS, false);
    body_scrolls(body);
    lv_obj_set_style_pad_top(body, 32, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(body, 32, LV_PART_MAIN);
    lv_obj_set_style_pad_row(body, 24, LV_PART_MAIN);
    const mesh_conv_t c = {.dm = false, .channel = s_info_ch};

    lv_obj_t *colA;
    lv_obj_t *colB;
    split_create(body, &colA, &colB);
    lv_obj_set_flex_align(colA, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(colA, 14, LV_PART_MAIN);
    channel_avatar(colA, 112);
    char name[48];
    char sub[96];
    char slot[32];
    conv_title(&c, name, sizeof name);
    lv_obj_t *nl = text(colA, name, &aether_font_32, C_T1);
    lv_label_set_long_mode(nl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_max_width(nl, LV_PCT(100), LV_PART_MAIN);
    if (s_info_ch == 0) {
        snprintf(slot, sizeof slot, "%s", M(M_CH_PRIMARY));
    } else {
        snprintf(slot, sizeof slot, M(M_CH_SLOT), (int)s_info_ch);
    }
    const mesh_region_t *region = mesh_region_by_code(s_cfg.region);
    snprintf(
        sub, sizeof sub, "%s · %s · %s", slot, mesh_config_display_name(&s_cfg), region ? region->name : "");
    text(colA, sub, &aether_font_20, C_T2);
    security_chip(colA, channel_security(s_info_ch), true);

    lv_obj_t *card = group_card(colB);
    lv_obj_t *ar = info_row(card, AETHER_SYM_BELL, M(M_CH_ALERTS), NULL, C_T1, NULL);
    lv_obj_t *sw = lv_switch_create(ar);
    lv_obj_set_size(sw, 88, 48);
    lv_obj_set_ext_click_area(sw, 20);
    lv_obj_set_style_bg_color(sw, lv_color_hex(C_ACC), LV_PART_INDICATOR | LV_STATE_CHECKED);
    if (!svc_mesh_alert_muted(&c)) {
        lv_obj_add_state(sw, LV_STATE_CHECKED);
    }
    lv_obj_add_event_cb(sw, chan_alert_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_t *aead_row = info_row(card, AETHER_SYM_SETTINGS, N(N_AEAD), NULL, C_T1, NULL);
    lv_obj_t *aead = lv_switch_create(aead_row);
    lv_obj_set_size(aead, 88, 48);
    lv_obj_set_ext_click_area(aead, 20);
    lv_obj_set_style_bg_color(aead, lv_color_hex(C_ACC), LV_PART_INDICATOR | LV_STATE_CHECKED);
    if (s_cfg.channels[s_info_ch].use_aead) {
        lv_obj_add_state(aead, LV_STATE_CHECKED);
    }
    if (!s_cfg.channels[s_info_ch].key_len) {
        lv_obj_add_state(aead, LV_STATE_DISABLED);
    }
    lv_obj_t *aead_note = text(colB, N(N_AEAD_NOTE), &aether_font_20, C_T2);
    lv_obj_set_width(aead_note, LV_PCT(100));
    lv_obj_t *aead_error = text(colB, "", &aether_font_20, C_BAD);
    lv_obj_set_width(aead_error, LV_PCT(100));
    lv_obj_set_hidden(aead_error, true);
    lv_obj_add_event_cb(aead, chan_aead_cb, LV_EVENT_VALUE_CHANGED, aead_error);
    info_row(card, AETHER_SYM_QR, M(M_CH_SHARE), M(M_CH_SHARE_SUB), C_T1, chan_share_cb);
    info_row(card, AETHER_SYM_SETTINGS, M(M_CH_SETTINGS), M(M_CH_SETTINGS_SUB), C_T1, chan_settings_cb);

    lv_obj_t *danger = group_card(colB);
    info_row(danger, AETHER_SYM_DELETE, M(M_CH_CLEAR), NULL, C_BAD, chan_clear_cb);
    if (s_info_ch != 0) {
        info_row(danger, AETHER_SYM_CLOSE, M(M_CH_REMOVE), NULL, C_BAD, chan_remove_cb);
    }
}

static void chan_info_open(void)
{
    if (s_open.dm) {
        return;
    }
    s_info_ch = s_open.channel;
    const os_view_t v = {.on_create = chan_info_create};
    os_view_push(&v);
}

static void whois_cb(lv_event_t *e)
{
    if (lv_event_get_user_data(e)) {
        s_node = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    }
    lv_obj_t *btn = lv_event_get_target(e);
    /* The text is the button's last child: child 0 is its icon, in the icon
     * font, where "Asked" draws as one tofu box per letter. */
    lv_obj_t *l = lv_obj_get_child(btn, -1);
    if (svc_mesh_request_nodeinfo(s_node) == SVC_MESH_TX_OK && l != NULL) {
        s_node_whois_asked = true;
        /* Answered on the button, where the eye already is. The name arrives
         * when it arrives -- usually seconds, and the list updates itself. */
        lv_label_set_text(l, M(M_ASKED));
    }
}

static void dm_cb(lv_event_t *e)
{
    if (e && lv_event_get_user_data(e)) {
        s_node = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    }
    const mesh_node_t *n = mesh_nodedb_find(s_node);
    if (n == NULL || !svc_mesh_can_dm(s_node)) {
        return;
    }

    s_open.dm = true;
    s_open.channel = 0;
    s_open.node = s_node;

    static char title[64];
    conv_title(&s_open, title, sizeof title);
    const os_view_t v = {.on_create = thread_create};
    os_view_push(&v);
}

/* The detail's scrolling body, so a redraw can put the reader back. */
static lv_obj_t *s_detail_body;

static void detail_refresh_async(void *p)
{
    (void)p;
    if (s_detail_root == NULL) {
        return;
    }
    const int32_t y = s_detail_body ? lv_obj_get_scroll_y(s_detail_body) : 0;
    lv_obj_clean(s_detail_root);
    node_detail_create(s_detail_root);
    if (s_detail_body) {
        lv_obj_update_layout(s_detail_root);
        lv_obj_scroll_to_y(s_detail_body, y, LV_ANIM_OFF);
    }
}

static void fav_cb(lv_event_t *e)
{
    if (lv_event_get_user_data(e)) {
        s_node = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    }
    const mesh_node_t *n = mesh_nodedb_find(s_node);
    if (n == NULL) {
        return;
    }
    mesh_nodedb_set_favourite(s_node, !n->favourite);
    mesh_nodedb_save();
    /* Rebuilt rather than patched: pinning moves the node in the list behind
     * this view, and a detail screen showing a state its list disagrees with is
     * the kind of thing nobody notices until it matters. From a timer, because
     * the redraw deletes the button being tapped. */
    lv_async_call(detail_refresh_async, NULL);
}

static void node_detail_deleted(lv_event_t *e)
{
    if (s_detail_root == lv_event_get_target(e)) {
        s_detail_root = NULL;
        s_detail_body = NULL;
    }
}

/* One action: glyph over label, with the standard touch height. */
static lv_obj_t *action_tile(
    lv_obj_t *grid, const char *sym, const char *label, bool primary, bool on, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = lv_button_create(grid);
    lv_obj_set_height(b, ROW_H);
    lv_obj_set_style_radius(b, 24, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    uint32_t bg;
    if (primary) {
        bg = C_ACC;
    } else if (on) {
        bg = C_ACC_DIM;
    } else {
        bg = c_s1();
    }
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(primary ? 0x6a50f0 : c_s2()), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(b, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(b, 8, LV_PART_MAIN);
    if (cb) {
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    }
    uint32_t fg;
    if (primary) {
        fg = 0xffffff;
    } else if (on) {
        fg = C_WARN;
    } else {
        fg = C_T1;
    }
    glyph(b, sym, &aether_icons_28, fg);
    lv_obj_t *l = text(b, label, &aether_font_20, primary ? 0xffffff : C_T1);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    os_ui_label_scroll_circular(l);
    return b;
}

static void grid_fill(lv_obj_t *grid)
{
    /* Portrait: the one to three actions share one row. Landscape: the column
     * is too narrow for three labels, so at most two per row, each row
     * centred: a lone action sits half-width in the middle of its row. */
    const uint32_t n = lv_obj_get_child_count(grid);
    const bool wide = screen_wide();
    if (wide) {
        lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
        lv_obj_set_style_pad_column(grid, 12, LV_PART_MAIN);
    }
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t *c = lv_obj_get_child(grid, i);
        lv_obj_set_width(c, LV_PCT(wide ? 47 : n == 3 ? 31 : n == 2 ? 48 : 100));
    }
}

/* A measurement: its name small above, its value large, a note under. */
static lv_obj_t *stat_tile(lv_obj_t *row, const char *k, const char *v, const char *sub)
{
    lv_obj_t *t = box(row);
    lv_obj_set_size(t, LV_PCT(48), LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(t, 120, LV_PART_MAIN);
    lv_obj_set_style_bg_color(t, lv_color_hex(c_s1()), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(t, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(t, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(t, 20, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(t, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_row(t, 2, LV_PART_MAIN);
    lv_obj_set_flex_flow(t, LV_FLEX_FLOW_COLUMN);
    text(t, k, &aether_font_20, C_T3);
    lv_obj_t *vr = box(t);
    lv_obj_set_size(vr, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(vr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(vr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_column(vr, 12, LV_PART_MAIN);
    lv_obj_t *vl = text(vr, v, &aether_font_32, C_T1);
    lv_label_set_long_mode(vl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_max_width(vl, LV_PCT(100), LV_PART_MAIN);
    if (sub && sub[0]) {
        lv_obj_t *s = text(t, sub, &aether_font_20, C_T2);
        lv_label_set_long_mode(s, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_width(s, LV_PCT(100));
    }
    return vr;
}

/* SIGNAL AS BARS: four steps a person can place at a glance, beside the dBm
 * for whoever wants the number. The steps follow received power alone; a node
 * we have never heard directly has no bars rather than an invented one. */
static int signal_level(int rssi)
{
    if (rssi == 0) {
        return 0;
    }
    if (rssi >= -75) {
        return 4;
    }
    if (rssi >= -90) {
        return 3;
    }
    if (rssi >= -105) {
        return 2;
    }
    return 1;
}

static lv_obj_t *signal_bars(lv_obj_t *parent, int level)
{
    uint32_t col;
    if (level >= 3) {
        col = C_OK;
    } else if (level == 2) {
        col = C_WARN;
    } else {
        col = C_BAD;
    }
    lv_obj_t *b = box(parent);
    lv_obj_set_size(b, LV_SIZE_CONTENT, 28);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_column(b, 3, LV_PART_MAIN);
    static const int32_t h[4] = {10, 16, 22, 28};
    for (int i = 0; i < 4; i++) {
        lv_obj_t *bar = box(b);
        lv_obj_set_size(bar, 7, h[i]);
        lv_obj_set_style_radius(bar, 2, LV_PART_MAIN);
        lv_obj_set_style_bg_color(bar, lv_color_hex(i < level ? col : 0x3a4350), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
    }
    return b;
}

/* WHAT A DETECTION SENSOR HAS SAID, from the message store rather than a copy
 * in the node table: the store already keeps every one, across reboots, and a
 * second record of the same events could only disagree with it. Newest first;
 * a scan of at most MESH_MSGS_MAX for each row drawn. */
typedef struct {
    bool any;           /* this node has sent a sensor message */
    const mesh_hist_t *event;         /* the newest event, or NULL */
    bool has_state;
    int state;         /* the newest heartbeat's value */
    int events_24h;
} sensor_sum_t;

static void sensor_summary(uint32_t num, sensor_sum_t *out)
{
    memset(out, 0, sizeof *out);
    const uint32_t now = now_s();
    for (int i = mesh_msgs_count() - 1; i >= 0; i--) {
        const mesh_hist_t *m = mesh_msgs_at(i);
        if (!m || m->from != num || !m->sensor) {
            continue;
        }
        out->any = true;
        if (m->sensor == MESH_SENSOR_STATE) {
            int v = 0;
            if (!out->has_state && mesh_sensor_classify(m->text, &v) == MESH_SENSOR_STATE) {
                out->has_state = true;
                out->state = v;
            }
            continue;
        }
        if (!out->event) {
            out->event = m;
        }
        if (m->time_s && m->time_s <= now && now - m->time_s < 86400u) {
            out->events_24h++;
        }
    }
}

#include "meshtastic_remote.inc"

/* Who: the avatar, both names, the id, the role and when it was last heard. */
static void node_hero(lv_obj_t *colA, const mesh_node_t *n)
{
    char v[80];
    char id[16];
    char nm[48];
    snprintf(id, sizeof id, "!%08x", (unsigned)n->num);
    lv_obj_t *hero = box(colA);
    lv_obj_set_size(hero, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(hero, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(hero, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(hero, 24, LV_PART_MAIN);
    node_avatar(hero, n->num, screen_wide() ? 96 : 112);
    lv_obj_t *hm = row_middle(hero);
    lv_obj_t *nr = box(hm);
    lv_obj_set_size(nr, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(nr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(nr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(nr, 10, LV_PART_MAIN);
    /* BOTH NAMES. The long one heads the screen; the short one, which is what
     * a map and the other apps show, sits under it beside the !id somebody
     * reads out against another device. */
    lv_obj_t *name = text(nr, mesh_nodedb_name(n, nm, sizeof nm), &aether_font_32, C_T1);
    lv_obj_set_width(name, 0);
    lv_obj_set_flex_grow(name, 1);
    os_ui_label_scroll_circular(name);
    if (n->favourite) {
        glyph(nr, AETHER_SYM_STAR, &aether_icons_28, C_WARN);
    }
    /* A User that omitted proto3's zero-valued role is CLIENT. A node learned
     * only from a packet header has no User yet, so its role stays unknown. */
    const char *role;
    if (n->has_role && role_name(n->role)) {
        role = role_name(n->role);
    } else if (!n->has_role && (n->long_name[0] || n->short_name[0])) {
        role = "CLIENT";
    } else {
        role = NULL;
    }
    if (n->short_name[0]) {
        snprintf(v, sizeof v, "%s · %s", n->short_name, id);
    } else {
        snprintf(v, sizeof v, "%s", id);
    }
    lv_obj_t *idl = text(hm, v, &aether_font_20, C_T2);
    lv_label_set_long_mode(idl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(idl, LV_PCT(100));
    if (role) {
        text(hm, role, &aether_font_20, C_T2);
    }
    if (n->last_heard_s) {
        char seen[16];
        char heard[48];
        ago(seen, sizeof seen, n->last_heard_s, now_s());
        snprintf(heard, sizeof heard, M(M_HEARD_AGO), seen);
        const bool recent = now_s() >= n->last_heard_s && now_s() - n->last_heard_s < 2 * 3600;
        text(hm, heard, &aether_font_20, recent ? C_OK : C_T3);
    }
}

static void node_actions(lv_obj_t *colA, const mesh_node_t *n)
{
    /* --- what to do -------------------------------------------------------- */
    bool returning_to_map = s_map_origin && os_view_depth() == 2 && app_maps_has_return();
    if (returning_to_map) {
        wide_button(colA, AETHER_SYM_MAPS, M(M_RETURN_MAP), false, return_map_cb, NULL);
    }
    /* Only worth offering when we do not already know. One transmission for a
     * name, against hours of waiting for their own periodic broadcast. */
    if (n->long_name[0] == '\0' && n->short_name[0] == '\0') {
        wide_button(colA, AETHER_SYM_PERSON, M(s_node_whois_asked ? M_ASKED : M_WHOIS), false, whois_cb,
            (void *)(uintptr_t)n->num);
    }

    lv_obj_t *grid = box(colA);
    lv_obj_set_size(grid, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(grid, 16, LV_PART_MAIN);
    /* Message first: writing to somebody is what a node detail is usually
     * opened for, and pinning is the housekeeping beside it. */
    if (svc_mesh_can_dm(n->num)) {
        action_tile(grid, AETHER_SYM_MESH, M(M_MESSAGE), true, false, dm_cb, (void *)(uintptr_t)n->num);
    }
    if (n->has_pos && !returning_to_map) {
        action_tile(
            grid, AETHER_SYM_MAPS, M(M_SHOW_MAP), false, false, show_node_map_cb, (void *)(uintptr_t)n->num);
    }
    action_tile(grid, AETHER_SYM_STAR, M(M_FAV), false, n->favourite, fav_cb, (void *)(uintptr_t)n->num);
    grid_fill(grid);
}

static void node_status_card(lv_obj_t *colA, const mesh_node_t *n)
{
    /* --- what they say about themselves ------------------------------------
     * Under their identity, the full width and the whole sentence: it is the one
     * thing on this screen they wrote, and the reason it is worth opening. */
    if (n->status[0]) {
        lv_obj_t *t = box(colA);
        lv_obj_set_size(t, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_style_bg_color(t, lv_color_hex(c_s1()), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(t, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_radius(t, 24, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(t, 20, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(t, 14, LV_PART_MAIN);
        lv_obj_set_style_pad_row(t, 6, LV_PART_MAIN);
        lv_obj_set_flex_flow(t, LV_FLEX_FLOW_COLUMN);
        lv_obj_t *head = box(t);
        lv_obj_set_size(head, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(head, 8, LV_PART_MAIN);
        glyph(head, AETHER_SYM_NOTES, &aether_icons_20, C_T3);
        lv_obj_t *k = text(head, M(M_STATUS), &aether_font_20, C_T3);
        lv_obj_set_flex_grow(k, 1);
        if (n->status_s && n->status_s <= now_s()) {
            char when[32];
            svc_mesh_fmt_age(when, sizeof when, now_s() - n->status_s);
            text(head, when, &aether_font_20, C_T3);
        }
        lv_obj_t *sv = text(t, n->status, &aether_font_26, C_T1);
        lv_label_set_long_mode(sv, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(sv, LV_PCT(100));
    }
}

static void node_sensor_card(lv_obj_t *colB, const mesh_node_t *n)
{
    /* --- what its sensor has said ------------------------------------------ */
    sensor_sum_t ss;
    sensor_summary(n->num, &ss);
    if (ss.any) {
        lv_obj_t *t = box(colB);
        lv_obj_set_size(t, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_style_bg_color(t, lv_color_hex(c_s1()), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(t, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_radius(t, 24, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(t, 20, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(t, 14, LV_PART_MAIN);
        lv_obj_set_style_pad_row(t, 6, LV_PART_MAIN);
        lv_obj_set_flex_flow(t, LV_FLEX_FLOW_COLUMN);
        lv_obj_t *head = box(t);
        lv_obj_set_size(head, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(head, 8, LV_PART_MAIN);
        glyph(head, SYM_SENSOR, &aether_icons_20, C_WARN);
        lv_obj_t *k = text(head, M(M_SENSOR), &aether_font_20, C_T3);
        lv_obj_set_flex_grow(k, 1);
        if (ss.event && ss.event->time_s && ss.event->time_s <= now_s()) {
            char when[32];
            svc_mesh_fmt_age(when, sizeof when, now_s() - ss.event->time_s);
            text(head, when, &aether_font_20, C_T3);
        }
        lv_obj_t *sv =
            text(t, ss.event ? ss.event->text : M(M_SENSOR_NONE), &aether_font_26, ss.event ? C_T1 : C_T2);
        lv_label_set_long_mode(sv, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(sv, LV_PCT(100));
        char sub[96];
        char cnt[48];
        snprintf(cnt, sizeof cnt, M(M_SENSOR_EVENTS), ss.events_24h);
        if (ss.has_state) {
            snprintf(sub, sizeof sub, "%s · %s", ss.state ? M(M_SENSOR_NOW_ON) : M(M_SENSOR_NOW_OFF), cnt);
        } else {
            snprintf(sub, sizeof sub, "%s", cnt);
        }
        text(t, sub, &aether_font_20, ss.has_state && ss.state ? C_WARN : C_T2);
    }
}

static void node_signal_tile(lv_obj_t *tiles, const mesh_node_t *n)
{
    /* The SNR only when we have one. It is not stored in the node file, so a
     * reloaded node has 0.0 — and printing "SNR 0.0" claims a measurement
     * nobody made. A missing number said missing beats a plausible zero. */
    if (n->rssi_dbm || n->snr_db != 0.0f) {
        char db[24];
        char snr[32] = "";
        if (n->rssi_dbm) {
            snprintf(db, sizeof db, "%d dBm", n->rssi_dbm);
        } else {
            snprintf(db, sizeof db, "—");
        }
        if (n->snr_db != 0.0f) {
            snprintf(snr, sizeof snr, "SNR %.1f dB", (double)n->snr_db);
        }
        lv_obj_t *vr = stat_tile(tiles, M(M_SIGNAL), db, snr);
        if (n->rssi_dbm) {
            signal_bars(vr, signal_level(n->rssi_dbm));
        }
        /* The receiver's gain step for that packet, where the radio reports
         * one (the LR2021): G13 is full gain, so a weak packet at a low step
         * was heard while something stronger had turned the gain down. Its
         * own line: next to the SNR it would not fit half a column. */
        if (n->agc_step) {
            char agc[16];
            snprintf(agc, sizeof agc, "AGC G%u", (unsigned)n->agc_step);
            lv_obj_t *g = text(lv_obj_get_parent(vr), agc, &aether_font_20, C_T2);
            lv_label_set_long_mode(g, LV_LABEL_LONG_MODE_DOTS);
            lv_obj_set_width(g, LV_PCT(100));
        }
    }
}

static void node_battery_tile(lv_obj_t *tiles, const mesh_node_t *n)
{
    char v[80];
    if (n->has_battery) {
        char volts[24] = "";
        if (n->has_voltage) {
            snprintf(volts, sizeof volts, "%.2f V", (double)n->voltage);
        }
        if (n->battery_pct > 100) {
            stat_tile(tiles, M(M_BATT), M(M_EXTERNAL_POWER), volts);
        } else {
            snprintf(v, sizeof v, "%u %%", n->battery_pct);
            stat_tile(tiles, M(M_BATT), v, volts);
        }
    }
}

static void node_distance_tile(lv_obj_t *tiles, const mesh_node_t *n)
{
    /* How far and which way, from our own fix -- when there is one, and not
     * for ourselves, where the answer is "here". */
    int32_t mylat;
    int32_t mylon;
    if (n->has_pos && n->num != s_cfg.node_num && svc_mesh_own_position(&mylat, &mylon)) {
        char dist[24];
        char rel[80];
        svc_mesh_fmt_distance(dist, sizeof dist, mesh_position_distance_m(mylat, mylon, n->lat, n->lon));
        if (!svc_mesh_fmt_relative(rel, sizeof rel, n->lat, n->lon)) {
            rel[0] = '\0';
        }
        /* The tile's value is the distance; its note is the bearing that
         * follows it in the relative text. */
        const char *dot = strstr(rel, " · ");
        stat_tile(tiles, M(M_DISTANCE), dist, dot ? dot + strlen(" · ") : rel);
    }
}

static void node_weather_tile(lv_obj_t *colB, const mesh_node_t *n)
{
    char v[80];
    /* The weather, when this node is a station: one line the way a person
     * reads it out, only the readings its sensor has, and under it how old
     * the reading is. Its own full-width tile, because three readings do not
     * fit half a row. */
    if (n->has_temperature || n->has_relative_humidity || n->has_barometric_pressure) {
        size_t used = 0;
        v[0] = '\0';
        if (n->has_temperature) {
            used += snprintf(v + used, sizeof v - used, "%.1f °C", (double)n->temperature_c);
        }
        if (n->has_relative_humidity && used < sizeof v) {
            used += snprintf(
                v + used, sizeof v - used, "%s%.0f %%", used ? " · " : "", (double)n->relative_humidity);
        }
        if (n->has_barometric_pressure && used < sizeof v) {
            snprintf(v + used, sizeof v - used, "%s%.0f hPa", used ? " · " : "",
                (double)n->barometric_pressure_hpa);
        }
        char seen[16];
        char heard[48];
        ago(seen, sizeof seen, n->env_heard_s, now_s());
        snprintf(heard, sizeof heard, M(M_HEARD_AGO), seen);
        lv_obj_t *env = stat_tile(colB, M(M_ENVIRONMENT), v, heard);
        lv_obj_set_width(lv_obj_get_parent(env), LV_PCT(100));
    }
}

/* Position, hardware and telemetry, as rows; hidden when there are none. */
static void node_facts_card(lv_obj_t *colB, const mesh_node_t *n)
{
    char v[80];
    lv_obj_t *c = group_card(colB);
    if (n->has_pos) {
        snprintf(v, sizeof v, "%.4f, %.4f", n->lat / 1e7, n->lon / 1e7);
        kv_row(c, M(M_POS), v, C_T1);
    }
    if (n->hw_model[0]) {
        char *end;
        unsigned long long hw = strtoull(n->hw_model, &end, 10);
        const char *model = *end == '\0' && hw <= UINT32_MAX ? mesh_hw_model_name((uint32_t)hw) : NULL;
        kv_row(c, "Hardware", model ? model : n->hw_model, C_T1);
    }
    /* A voltage without a battery level has no tile to sit in. */
    if (n->has_voltage && !n->has_battery) {
        snprintf(v, sizeof v, "%.2f V", (double)n->voltage);
        kv_row(c, M(M_VOLTAGE), v, C_T1);
    }
    if (n->has_channel_utilization) {
        snprintf(v, sizeof v, "%.1f %%", (double)n->channel_utilization);
        kv_row(c, M(M_CHANNEL_UTIL), v, C_T1);
    }
    if (n->has_air_util_tx) {
        snprintf(v, sizeof v, "%.2f %%", (double)n->air_util_tx);
        kv_row(c, M(M_AIR_UTIL_TX), v, C_T1);
    }
    if (n->has_uptime) {
        svc_mesh_fmt_span(v, sizeof v, n->uptime_seconds);
        kv_row(c, N(N_TELEM_UPTIME), v, C_T1);
    }
    if (n->has_current) {
        snprintf(v, sizeof v, "%.0f mA", (double)n->current_ma);
        kv_row(c, N(N_POWER_CURRENT), v, C_T1);
    }
    if (lv_obj_get_child_count(c) == 0) {
        lv_obj_set_hidden(c, true);
    }
}

static void node_detail_create(lv_obj_t *root)
{
    s_detail_root = root;
    lv_obj_remove_event_cb(root, node_detail_deleted);
    lv_obj_add_event_cb(root, node_detail_deleted, LV_EVENT_DELETE, NULL);
    lv_obj_t *body = frame(root, SEC_NODES, false);
    s_detail_body = body;
    body_scrolls(body);
    lv_obj_set_style_pad_top(body, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(body, 32, LV_PART_MAIN);
    lv_obj_set_style_pad_row(body, 24, LV_PART_MAIN);

    const mesh_node_t *n = mesh_nodedb_find(s_node);
    if (n == NULL) {
        empty(body, M(M_NONODES), M(M_QUIET));
        return;
    }

    lv_obj_t *colA;
    lv_obj_t *colB;
    split_create(body, &colA, &colB);

    /* --- who -------------------------------------------------------------- */
    char v[80];
    node_hero(colA, n);

    node_actions(colA, n);

    node_status_card(colA, n);

    if (n->num != s_cfg.node_num) {
        trace_card_create(colB, n->num);
    }

    node_sensor_card(colB, n);

    /* --- what we know ------------------------------------------------------ */
    lv_obj_t *tiles = box(colB);
    lv_obj_set_size(tiles, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(tiles, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(tiles, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(tiles, 16, LV_PART_MAIN);

    node_signal_tile(tiles, n);
    if (n->hops >= 0) {
        hops_text(v, sizeof v, n->hops);
        stat_tile(tiles, M(M_HOPS_LBL), v, NULL);
    }
    node_battery_tile(tiles, n);
    node_distance_tile(tiles, n);
    /* An odd last tile takes the row. */
    const uint32_t tn = lv_obj_get_child_count(tiles);
    if (tn % 2 == 1) {
        lv_obj_set_width(lv_obj_get_child(tiles, tn - 1), LV_PCT(100));
    }
    if (tn == 0) {
        lv_obj_set_hidden(tiles, true);
    }

    node_weather_tile(colB, n);

    node_facts_card(colB, n);
    if (n->num != s_cfg.node_num) {
        remote_node_create(body, colA, colB, n->num);
    }
}

/* The detail only snapshots the service's last route. Transmitting is confined
 * to trace_retry_cb: opening, rebuilding and folding this card never send. */
typedef struct trace_card {
    lv_obj_t *root, *countdown;
    lv_timer_t *timer;
    uint32_t target, seen_rev, seen_nodes_rev;
    svc_mesh_tx_t send_error;
    bool expanded, wake_held;
    struct trace_card *next;
} trace_card_t;

static trace_card_t *s_trace_cards;
/* Keep the last view's fold/error state across a detail refresh. Each live
 * card owns its target, so covered or nested node views cannot retarget it. */
static uint32_t s_trace_saved_target;
static bool s_trace_saved_expanded;
static svc_mesh_tx_t s_trace_saved_error;

static void trace_wake_sync(trace_card_t *ctx, const svc_mesh_trace_t *snap)
{
    const bool waiting = ctx->root && ctx->send_error == SVC_MESH_TX_OK && snap->target == ctx->target &&
                         (snap->state == SVC_MESH_TRACE_QUEUED || snap->state == SVC_MESH_TRACE_WAITING);
    if (waiting && !ctx->wake_held) {
        os_power_wake_lock();
        ctx->wake_held = true;
    } else if (!waiting && ctx->wake_held) {
        os_power_wake_unlock();
        ctx->wake_held = false;
    }
}

static const char *trace_name(uint32_t num, char *buf, size_t cap)
{
    if (num == s_cfg.node_num) {
        return M(M_YOU);
    }
    if (num == MESH_NODE_BROADCAST || num == 0) {
        return M(M_TRACE_UNKNOWN);
    }
    const mesh_node_t *n = mesh_nodedb_find(num);
    if (n) {
        return mesh_nodedb_name(n, buf, cap);
    }
    snprintf(buf, cap, "!%08x", (unsigned)num);
    return buf;
}

static void trace_path_text(
    char *out, size_t cap, uint32_t first, const uint32_t *route, uint8_t count, uint32_t last)
{
    char fallback[48];
    snprintf(out, cap, "%s", trace_name(first, fallback, sizeof fallback));
    for (uint8_t i = 0; i <= count; i++) {
        const size_t used = strlen(out);
        if (used >= cap - 1) {
            break;
        }
        snprintf(out + used, cap - used, "  ›  %s",
            trace_name(i < count ? route[i] : last, fallback, sizeof fallback));
    }
}

/* Up to four hops per row, then wrap vertically with the rest of the detail.
 * Prefer the map's short name in these narrow slots; a full-name/ID fallback
 * retains its text and scrolls when it does not fit. */
static void trace_hop(lv_obj_t *path, uint32_t num, int index, int count, bool has_snr, int32_t snr_q4)
{
    const int columns = count < 4 ? count : 4;
    lv_obj_t *hop = box(path);
    lv_obj_set_size(hop, LV_PCT(100 / columns), LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(hop, 88, 0);
    lv_obj_set_flex_flow(hop, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(hop, 6, 0);
    lv_obj_set_flex_align(hop, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *track = box(hop);
    lv_obj_set_size(track, LV_PCT(100), 18);
    lv_obj_t *link = box(track);
    lv_obj_set_size(link, LV_PCT(index == 0 || index == count - 1 ? 50 : 100), 2);
    lv_obj_set_style_bg_color(link, lv_color_hex(c_ln()), 0);
    lv_obj_set_style_bg_opa(link, LV_OPA_COVER, 0);
    lv_obj_align(link, index == 0 ? LV_ALIGN_RIGHT_MID : LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_t *dot = box(track);
    lv_obj_set_size(dot, 12, 12);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(dot, lv_color_hex(index == count - 1 ? C_OK : C_T2), 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    lv_obj_center(dot);
    char fallback[48];
    const mesh_node_t *node = mesh_nodedb_find(num);
    const char *label =
        node && node->short_name[0] ? node->short_name : trace_name(num, fallback, sizeof fallback);
    lv_obj_t *name = text(hop, label, &aether_font_20, C_T1);
    lv_obj_set_width(name, LV_PCT(94));
    lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);
    os_ui_label_scroll_circular(name);
    if (has_snr && snr_q4 != -128) {
        char db[24];
        snprintf(db, sizeof db, "%.1f dB", snr_q4 / 4.0);
        lv_obj_t *snr = text(hop, db, &aether_font_20, C_T2);
        lv_obj_set_width(snr, LV_PCT(94));
        lv_obj_set_style_text_align(snr, LV_TEXT_ALIGN_CENTER, 0);
        os_ui_label_scroll_circular(snr);
    }
}

static const char *trace_tx_error(svc_mesh_tx_t error)
{
    switch (error) {
    case SVC_MESH_TX_NO_RADIO:
        return M(M_TX_NORADIO);
    case SVC_MESH_TX_NO_CHANNEL:
        return M(M_TX_NOCHANNEL);
    case SVC_MESH_TX_DUTY_SPENT:
        return M(M_TX_DUTY);
    case SVC_MESH_TX_BUSY:
        return M(M_TX_BUSY);
    default:
        return M(M_TRACE_FAILED);
    }
}

static void trace_redraw(trace_card_t *ctx);
static void trace_redraw_async(void *ctx)
{
    trace_redraw(ctx);
}

static void trace_retry_cb(lv_event_t *e)
{
    trace_card_t *ctx = lv_event_get_user_data(e);
    ctx->send_error = svc_mesh_trace_start(ctx->target);
    ctx->expanded = true;
    lv_async_call(trace_redraw_async, ctx);
}

static void trace_fold_cb(lv_event_t *e)
{
    trace_card_t *ctx = lv_event_get_user_data(e);
    ctx->expanded = !ctx->expanded;
    lv_async_call(trace_redraw_async, ctx);
}

static void trace_redraw(trace_card_t *ctx)
{
    if (!ctx->root) {
        return;
    }
    svc_mesh_trace_t snap;
    svc_mesh_trace_snapshot(&snap);
    trace_wake_sync(ctx, &snap);
    ctx->seen_rev = snap.revision;
    ctx->seen_nodes_rev = mesh_nodedb_revision();
    const bool matching = snap.target == ctx->target;
    const bool idle = !matching || snap.state == SVC_MESH_TRACE_IDLE;
    const bool received =
        matching && ctx->send_error == SVC_MESH_TX_OK && snap.state == SVC_MESH_TRACE_RECEIVED;
    const bool waiting = matching && ctx->send_error == SVC_MESH_TX_OK &&
                         (snap.state == SVC_MESH_TRACE_QUEUED || snap.state == SVC_MESH_TRACE_WAITING);
    lv_obj_t *card = ctx->root;
    ctx->countdown = NULL;
    lv_obj_clean(card);

    lv_obj_t *head = box(card);
    lv_obj_set_size(head, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(head, 8, 0);
    lv_obj_t *title = box(head);
    lv_obj_set_size(title, 0, OS_ROW_MIN);
    lv_obj_set_flex_grow(title, 1);
    lv_obj_set_flex_flow(title, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(title, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(title, 10, 0);
    glyph(title, AETHER_SYM_ROUTE, &aether_icons_28, C_ACC_TXT);
    lv_obj_t *heading = text(title, M(M_TRACE_TITLE), &aether_font_26, C_T1);
    lv_obj_set_width(heading, 0);
    lv_obj_set_flex_grow(heading, 1);
    os_ui_label_scroll_circular(heading);
    if (received && ctx->expanded) {
        lv_obj_set_clickable(title, true);
        lv_obj_add_event_cb(title, trace_fold_cb, LV_EVENT_CLICKED, ctx);
        lv_obj_t *chevron = glyph(title, AETHER_SYM_CHEVRON, &aether_icons_20, C_T2);
        lv_obj_set_style_transform_rotation(chevron, 2700, 0);
    }
    int action;
    const bool sent = ctx->send_error == SVC_MESH_TX_OK;
    if (waiting) {
        action = M_TRACE_RUNNING;
    } else if (sent && idle) {
        action = M_TRACE_ACTION;
    } else if (sent && received) {
        action = M_TRACE_REFRESH;
    } else {
        action = M_TRACE_RETRY;
    }
    lv_obj_t *query = lv_button_create(head);
    lv_obj_set_size(query, 154, OS_ROW_MIN);
    lv_obj_set_style_bg_opa(query, LV_OPA_TRANSP, 0);
    lv_obj_set_style_shadow_width(query, 0, 0);
    lv_obj_set_style_pad_all(query, 0, 0);
    lv_obj_set_flex_flow(query, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(query, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(query, 8, 0);
    glyph(query, AETHER_SYM_REFRESH, &aether_icons_20, C_ACC_TXT);
    lv_obj_t *action_text = text(query, M(action), &aether_font_20, C_ACC_TXT);
    lv_obj_set_width(action_text, 120);
    os_ui_label_scroll_circular(action_text);
    lv_obj_add_event_cb(query, trace_retry_cb, LV_EVENT_CLICKED, ctx);
    if (waiting) {
        lv_obj_add_state(query, LV_STATE_DISABLED);
    }

    const char *status = M(M_TRACE_IDLE);
    uint32_t status_color = c_s2();
    uint32_t foreground = C_T2;
    if (ctx->send_error != SVC_MESH_TX_OK) {
        status = trace_tx_error(ctx->send_error);
        status_color = C_WARN_DIM;
        foreground = C_WARN;
    } else if (!idle) {
        switch (snap.state) {
        case SVC_MESH_TRACE_QUEUED:
            status = M(M_TRACE_QUEUED);
            status_color = C_ACC_DIM;
            foreground = C_ACC_TXT;
            break;
        case SVC_MESH_TRACE_WAITING:
            status = M(M_TRACE_WAITING);
            status_color = C_ACC_DIM;
            foreground = C_ACC_TXT;
            break;
        case SVC_MESH_TRACE_RECEIVED:
            status = M(M_TRACE_RECEIVED);
            status_color = C_OK_DIM;
            foreground = C_OK;
            break;
        case SVC_MESH_TRACE_TIMEOUT:
            status = M(M_TRACE_TIMEOUT);
            status_color = C_WARN_DIM;
            foreground = C_WARN;
            break;
        case SVC_MESH_TRACE_FAILED:
            status = M(M_TRACE_FAILED);
            status_color = C_WARN_DIM;
            foreground = C_WARN;
            break;
        default:
            break;
        }
    }
    lv_obj_t *banner = box(card);
    lv_obj_set_size(banner, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(banner, 48, 0);
    lv_obj_set_style_bg_color(banner, lv_color_hex(status_color), 0);
    lv_obj_set_style_bg_opa(banner, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(banner, 12, 0);
    lv_obj_set_style_pad_hor(banner, 14, 0);
    lv_obj_set_style_pad_ver(banner, 10, 0);
    lv_obj_set_style_pad_column(banner, 8, 0);
    lv_obj_set_flex_flow(banner, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(banner, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    char detail[100];
    if (matching && snap.state == SVC_MESH_TRACE_FAILED && snap.routing_error &&
        ctx->send_error == SVC_MESH_TX_OK) {
        snprintf(detail, sizeof detail, "%s (%u)", status, (unsigned)snap.routing_error);
        status = detail;
    }
    lv_obj_t *st = text(banner, status, &aether_font_20, foreground);
    lv_obj_set_width(st, 0);
    lv_obj_set_flex_grow(st, 1);
    lv_label_set_long_mode(st, LV_LABEL_LONG_MODE_WRAP);
    if (waiting) {
        lv_obj_t *spin = lv_spinner_create(banner);
        lv_obj_set_size(spin, 24, 24);
        lv_spinner_set_anim_params(spin, 900, 200);
        ctx->countdown = text(banner, "", &aether_font_20, C_T2);
        lv_obj_set_width(ctx->countdown, 64);
        lv_label_set_long_mode(ctx->countdown, LV_LABEL_LONG_MODE_CLIP);
        if (snap.state == SVC_MESH_TRACE_WAITING) {
            lv_label_set_text_fmt(ctx->countdown, "%u s", (unsigned)snap.seconds_remaining);
        }
    }
    if (!received) {
        return;
    }

    if (!ctx->expanded) {
        lv_obj_t *fold = box(card);
        lv_obj_set_size(fold, LV_PCT(100), OS_ROW_MIN);
        lv_obj_set_clickable(fold, true);
        lv_obj_add_event_cb(fold, trace_fold_cb, LV_EVENT_CLICKED, ctx);
        lv_obj_set_flex_flow(fold, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(fold, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_t *middle = row_middle(fold);
        text(middle, M(M_TRACE_EXPAND), &aether_font_20, C_T2);
        char summary[1024];
        trace_path_text(
            summary, sizeof summary, s_cfg.node_num, snap.route.route, snap.route.route_count, ctx->target);
        lv_obj_t *path_text = text(middle, summary, &aether_font_20, C_T1);
        lv_obj_set_width(path_text, LV_PCT(100));
        os_ui_label_scroll_circular(path_text);
        lv_obj_t *chevron = glyph(fold, AETHER_SYM_CHEVRON, &aether_icons_28, C_ACC_TXT);
        lv_obj_set_style_transform_rotation(chevron, 900, 0);
        return;
    }
    lv_obj_t *outward = text(card, M(M_TRACE_OUTWARD), &aether_font_20, C_T2);
    lv_obj_set_style_margin_top(outward, 16, 0);
    lv_obj_t *path = box(card);
    lv_obj_set_size(path, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(path, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_row(path, 12, 0);
    const int count = snap.route.route_count + 2;
    trace_hop(path, s_cfg.node_num, 0, count, false, 0);
    for (uint8_t i = 0; i < snap.route.route_count; i++) {
        trace_hop(path, snap.route.route[i], i + 1, count, i < snap.route.snr_towards_count,
            snap.route.snr_towards[i]);
    }
    const bool dest_snr = snap.route.snr_towards_count > snap.route.route_count;
    trace_hop(path, ctx->target, count - 1, count, dest_snr,
        dest_snr ? snap.route.snr_towards[snap.route.route_count] : 0);
    hairline(card, 0);
    text(card, M(M_TRACE_RETURN), &aether_font_20, C_T2);
    char back[1024];
    const char *back_text = M(M_TRACE_RETURN_UNKNOWN);
    if (snap.route.route_back_count || snap.return_hops == 0) {
        trace_path_text(back, sizeof back, ctx->target, snap.route.route_back, snap.route.route_back_count,
            s_cfg.node_num);
        back_text = back;
    }
    lv_obj_t *back_label = text(card, back_text, &aether_font_20, C_T1);
    lv_obj_set_width(back_label, LV_PCT(100));
    lv_label_set_long_mode(back_label, LV_LABEL_LONG_MODE_WRAP);
}

static void trace_tick(lv_timer_t *timer)
{
    trace_card_t *ctx = lv_timer_get_user_data(timer);
    svc_mesh_trace_t snap;
    svc_mesh_trace_snapshot(&snap);
    trace_wake_sync(ctx, &snap);
    if (ctx->root && (snap.revision != ctx->seen_rev || mesh_nodedb_revision() != ctx->seen_nodes_rev)) {
        trace_redraw(ctx);
    } else if (ctx->countdown && snap.state == SVC_MESH_TRACE_WAITING && snap.target == ctx->target) {
        lv_label_set_text_fmt(ctx->countdown, "%u s", (unsigned)snap.seconds_remaining);
    }
}

static void trace_card_stop(trace_card_t *ctx)
{
    lv_async_call_cancel(trace_redraw_async, ctx);
    if (ctx->timer) {
        lv_timer_delete(ctx->timer);
        ctx->timer = NULL;
    }
    if (ctx->wake_held) {
        os_power_wake_unlock();
        ctx->wake_held = false;
    }
    ctx->countdown = NULL;
}

static void trace_card_deleted(lv_event_t *e)
{
    trace_card_t *ctx = lv_event_get_user_data(e);
    trace_card_stop(ctx);
    s_trace_saved_target = ctx->target;
    s_trace_saved_expanded = ctx->expanded;
    s_trace_saved_error = ctx->send_error;
    trace_card_t **entry = &s_trace_cards;
    while (*entry && *entry != ctx) {
        entry = &(*entry)->next;
    }
    if (*entry) {
        *entry = ctx->next;
    }
    lv_free(ctx);
}

static void trace_card_create(lv_obj_t *parent, uint32_t target)
{
    trace_card_t *ctx = lv_malloc_zeroed(sizeof *ctx);
    if (!ctx) {
        return;
    }
    ctx->target = target;
    if (s_trace_saved_target == target) {
        ctx->expanded = s_trace_saved_expanded;
        ctx->send_error = s_trace_saved_error;
    }
    ctx->next = s_trace_cards;
    s_trace_cards = ctx;
    ctx->root = box(parent);
    lv_obj_set_size(ctx->root, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(ctx->root, lv_color_hex(c_s1()), 0);
    lv_obj_set_style_bg_opa(ctx->root, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(ctx->root, 24, 0);
    lv_obj_set_style_pad_hor(ctx->root, 20, 0);
    lv_obj_set_style_pad_bottom(ctx->root, 20, 0);
    lv_obj_set_style_pad_row(ctx->root, 8, 0);
    lv_obj_set_flex_flow(ctx->root, LV_FLEX_FLOW_COLUMN);
    lv_obj_add_event_cb(ctx->root, trace_card_deleted, LV_EVENT_DELETE, ctx);
    trace_redraw(ctx);
    ctx->timer = lv_timer_create(trace_tick, 200, ctx);
}

/* Pushing a node detail, in one place. The row, the map's card and a long
 * press on a message all want the same thing. */
static void node_open(uint32_t num)
{
    const mesh_node_t *n = mesh_nodedb_find(num);
    if (n == NULL) {
        return;
    }
    s_node_whois_asked = svc_mesh_request_recent_nodeinfo(num);
    s_node = num;

    static char title[64];
    char nm[48];
    snprintf(title, sizeof title, "%s", mesh_nodedb_name(n, nm, sizeof nm));
    const os_view_t v = {.on_create = node_detail_create};
    os_view_push(&v);
}

static void node_open_cb(lv_event_t *e)
{
    if (os_list_click_blocked(s_list, e)) {
        return;
    }
    const int index = (int)(intptr_t)lv_event_get_user_data(e);
    const mesh_node_t *n = mesh_nodedb_at(index);
    if (n != NULL) {
        node_open(n->num);
    }
}

/* --- searching and sorting the node list ----------------------------------
 *
 * WHY AN INDEX RATHER THAN SORTING THE TABLE. mesh_nodedb keeps its own order
 * -- favourites first, then most recently heard -- and computes it on insert
 * precisely so a list does not re-sort under a finger. Reordering the table to
 * suit a screen would break that for everybody, and would make the node the
 * router refers to by index a moving target. So the screen keeps its own view
 * of the table and the table stays as it was.
 *
 * A search matches the NAME OR THE ID, because most nodes here have no name
 * yet: they only arrive in NODEINFO packets, which a stock node broadcasts
 * every few hours. Searching a list where two thirds of the entries read
 * "!49b66db0" has to be able to match that too. */
typedef enum {
    SORT_RECENT = 0,
    SORT_NAME,
    SORT_HOPS,
    SORT_SIGNAL,
    SORT_COUNT
} node_sort_t;

/* A FILTER, not a fifth sort, and it lives on its own chip for that reason.
 * Favourites already sort to the top; this is for when the list is long enough
 * that "the top" is still two hundred nodes away from the ones that matter. */
static bool s_fav_only;

static node_sort_t s_sort;
static char s_search[24];
EXT_RAM_BSS_ATTR static uint16_t s_idx[MESH_NODES_MAX];
static int s_idx_n;

/* Case-insensitive substring, ASCII. Node names are Latin here and a full
 * Unicode fold would be a lot of table for a search box. */
static bool contains_ci(const char *hay, const char *needle)
{
    if (needle[0] == '\0') {
        return true;
    }
    const size_t nl = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nl && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nl) {
            return true;
        }
    }
    return false;
}

static int cmp_nodes(const void *a, const void *b)
{
    const mesh_node_t *x = mesh_nodedb_at(*(const uint16_t *)a);
    const mesh_node_t *y = mesh_nodedb_at(*(const uint16_t *)b);
    if (x == NULL || y == NULL) {
        return 0;
    }

    char xb[48];
    char yb[48];
    switch (s_sort) {
    case SORT_NAME:
        return strcasecmp(mesh_nodedb_name(x, xb, sizeof xb), mesh_nodedb_name(y, yb, sizeof yb));
    case SORT_HOPS: {
        /* Unknown sorts last, not first: -1 would otherwise put every node that
         * never told us its hop start at the top of a list about nearness. */
        const int hx = x->hops < 0 ? 99 : x->hops;
        const int hy = y->hops < 0 ? 99 : y->hops;
        if (hx != hy) {
            return hx - hy;
        }
        break;
    }
    case SORT_SIGNAL:
        if (x->rssi_dbm != y->rssi_dbm) {
            return y->rssi_dbm - x->rssi_dbm;
        }
        break;
    default:
        break;
    }
    /* Ties, and SORT_RECENT itself: newest first. */
    if (x->last_heard_s != y->last_heard_s) {
        return (y->last_heard_s > x->last_heard_s) ? 1 : -1;
    }
    return 0;
}

static void rebuild_index(void)
{
    s_idx_n = 0;
    const int n = mesh_nodedb_count();
    for (int i = 0; i < n && i < MESH_NODES_MAX; i++) {
        const mesh_node_t *nd = mesh_nodedb_at(i);
        if (nd == NULL) {
            continue;
        }
        if (nd->num == s_cfg.node_num) {
            continue;
        }
        if (s_fav_only && !nd->favourite) {
            continue;
        }
        if (s_search[0] != '\0') {
            char nm[48];
            char id[16];
            snprintf(id, sizeof id, "!%08x", (unsigned)nd->num);
            if (!contains_ci(mesh_nodedb_name(nd, nm, sizeof nm), s_search) && !contains_ci(id, s_search) &&
                !contains_ci(nd->short_name, s_search) && !contains_ci(nd->status, s_search)) {
                continue;
            }
        }
        s_idx[s_idx_n++] = (uint16_t)i;
    }
    if (s_idx_n > 1) {
        qsort(s_idx, (size_t)s_idx_n, sizeof s_idx[0], cmp_nodes);
    }
}

/* THEIR STATUS, UNDER THEIR NAME, the way every Meshtastic client draws it:
 * the Notes glyph in a quiet colour and the sentence in the ordinary one --
 * never tinted, because it is their words and not our verdict. One line here,
 * because the list is virtual at a fixed pitch. */
static void status_line(lv_obj_t *parent, const char *sym, uint32_t sym_col, const char *status)
{
    lv_obj_t *r = box(parent);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(r, 8, LV_PART_MAIN);
    glyph(r, sym, &aether_icons_20, sym_col);
    lv_obj_t *t = text(r, status, &aether_font_20, C_T1);
    lv_obj_set_width(t, 0);
    lv_obj_set_flex_grow(t, 1);
    /* One line that scrolls when it does not fit, rather than dots: the
     * sentence is short enough to be read whole, and the row stays at its
     * fixed pitch. Still when it fits. */
    os_ui_label_scroll_circular(t);
}

static void node_row(lv_obj_t *parent, int index, void *user)
{
    (void)user;
    if (index < 0 || index >= s_idx_n) {
        return;
    }
    const int real = s_idx[index];
    const mesh_node_t *n = mesh_nodedb_at(real);
    if (n == NULL) {
        return;
    }

    /* One direct child of the virtual list, ROW_H tall: the list itself is the
     * card, and this row carries its own hairline. */
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_set_size(row, LV_PCT(100), ROW_H);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    row_style(row);
    lv_obj_set_style_pad_ver(row, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(row, node_open_cb, LV_EVENT_CLICKED, (void *)(intptr_t)real);
    if (index > 0) {
        lv_obj_t *h = box(row);
        lv_obj_set_floating(h, true);
        lv_obj_set_size(h, LV_PCT(100), 2);
        lv_obj_set_style_bg_color(h, lv_color_hex(c_ln()), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(h, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_align(h, LV_ALIGN_TOP_LEFT, AVATAR + 20, 0);
    }

    node_avatar(row, n->num, AVATAR);
    lv_obj_t *mid = row_middle(row);
    lv_obj_t *nr = box(mid);
    lv_obj_set_size(nr, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(nr, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(nr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(nr, 8, LV_PART_MAIN);
    char nm[48];
    lv_obj_t *name = text(nr, mesh_nodedb_name(n, nm, sizeof nm), &aether_font_26, C_T1);
    lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_max_width(name, LV_PCT(88), LV_PART_MAIN);
    /* One mark for a favourite, the same star as the detail and the filter. */
    if (n->favourite) {
        glyph(nr, AETHER_SYM_STAR, &aether_icons_20, C_WARN);
    }
    sensor_sum_t ss;
    sensor_summary(n->num, &ss);
    if (ss.any) {
        glyph(nr, SYM_SENSOR, &aether_icons_20, C_WARN);
    }

    /* Wide enough for the worst case the compiler can prove: -Werror=format-
     * truncation is right to insist rather than let a line silently lose its end. */
    char hops[32];
    char seen[16];
    char sub[160];
    char dist[24] = "";
    hops_text(hops, sizeof hops, n->hops);
    ago(seen, sizeof seen, n->last_heard_s, now_s());
    int32_t lat;
    int32_t lon;
    if (n->has_pos && svc_mesh_own_position(&lat, &lon)) {
        svc_mesh_fmt_distance(dist, sizeof dist, mesh_position_distance_m(lat, lon, n->lat, n->lon));
    }
    if (n->long_name[0] == '\0' && n->short_name[0] == '\0') {
        snprintf(sub, sizeof sub, "%s · %s · %s", hops, seen, M(M_NEVER));
    } else if (dist[0]) {
        snprintf(sub, sizeof sub, "%s · %s · %s", hops, seen, dist);
    } else {
        snprintf(sub, sizeof sub, "%s · %s", hops, seen);
    }
    lv_obj_t *meta = line(mid, sub, C_T2);
    lv_obj_set_style_text_font(meta, &aether_font_20, LV_PART_MAIN);
    /* Their own words first; a sensor that publishes none says what it last
     * detected, and when. */
    if (n->status[0]) {
        status_line(mid, AETHER_SYM_NOTES, C_T3, n->status);
    } else if (ss.event) {
        char ev[MESH_TEXT_MAX + 24];
        char when[16];
        ago(when, sizeof when, ss.event->time_s, now_s());
        snprintf(ev, sizeof ev, "%s · %s", ss.event->text, when);
        status_line(mid, SYM_SENSOR, C_WARN, ev);
    }

    /* Sideways there is room for the battery as its own column. */
    if (screen_wide() && n->has_battery) {
        char bat[16];
        if (n->battery_pct > 100) {
            snprintf(bat, sizeof bat, "%s", AETHER_SYM_PLUG);
        } else {
            snprintf(bat, sizeof bat, "%u %%", n->battery_pct);
        }
        lv_obj_t *bl = text(row, bat, n->battery_pct > 100 ? &aether_icons_20 : &aether_font_20,
            n->battery_pct <= 15 ? C_BAD : C_T2);
        lv_obj_set_width(bl, 96);
        lv_obj_set_style_text_align(bl, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    }

    lv_obj_t *right = box(row);
    lv_obj_set_size(right, 72, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(right, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_row(right, 4, LV_PART_MAIN);
    signal_bars(right, signal_level(n->rssi_dbm));
    if (n->rssi_dbm) {
        char db[12];
        snprintf(db, sizeof db, "%d", n->rssi_dbm);
        text(right, db, &aether_font_20, C_T3);
    }
}

/* ================================================================ waypoints */

static uint32_t s_wp;                 /* the waypoint the detail view shows */
static bool s_wp_map_origin;      /* opened from the map's card: Back returns there */
static lv_obj_t *s_wp_detail_root;
static lv_obj_t *s_wp_err;
static uint32_t s_seen_wps_rev;

static bool wp_back(void)
{
    return s_wp_map_origin && app_maps_return();
}
static void wp_return_map_cb(lv_event_t *e)
{
    (void)e;
    wp_back();
}

static void wp_show_map(uint32_t id)
{
    const mesh_wp_t *w = mesh_wps_find(id);
    if (w == NULL) {
        return;
    }
    app_maps_focus_waypoint(id, w->lat / 1e7, w->lon / 1e7);
    os_app_open("maps");
}

static void wp_map_cb(lv_event_t *e)
{
    (void)e;
    wp_show_map(s_wp);
}

/* The forms' and the pin screens' full-width buttons. The colours callers pass
 * are the roles they always meant -- accent, plain, quiet, danger -- mapped
 * onto this palette in one place. */
static lv_obj_t *big_button(
    lv_obj_t *parent, const char *label, uint32_t bg, uint32_t fg, lv_event_cb_t cb, void *ud)
{
    uint32_t b_col = c_s2();
    uint32_t f_col = fg;
    if (bg == 0x1f6feb) {
        b_col = C_ACC;
        f_col = 0xffffff;
    } else if (bg == 0x0d1117) {
        b_col = c_s1();
    } else if (bg == 0x8b2c31) {
        b_col = 0xb3272b;
    }
    if (fg == 0xe6edf3) {
        f_col = C_T1;
    } else if (fg == 0xff7b72) {
        f_col = C_BAD;
    } else if (fg == 0x6e7681) {
        f_col = C_T3;
    }
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(b_col), LV_PART_MAIN);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    if (cb) {
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    }
    lv_obj_t *l = text(b, label, &aether_font_26, f_col);
    lv_obj_center(l);
    return b;
}

static void modal_caption(lv_obj_t *card, const char *text)
{
    lv_obj_t *l = lv_label_create(card);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(0x8a949e), LV_PART_MAIN);
}

/* ---- delete -------------------------------------------------------------- */

static void wp_delete_do(bool everyone)
{
    os_modal_close();
    const svc_mesh_tx_t r = svc_mesh_waypoint_delete(s_wp, everyone);
    if (r != SVC_MESH_TX_OK) {
        if (s_wp_err) {
            lv_label_set_text(s_wp_err, wp_tx_error(r));
            lv_obj_set_hidden(s_wp_err, false);
        }
        return;
    }
    if (wp_back()) {
        return;
    }
    os_view_pop();
}

static void wp_del_me_cb(lv_event_t *e)
{
    (void)e;
    wp_delete_do(false);
}
static void wp_del_all_cb(lv_event_t *e)
{
    (void)e;
    wp_delete_do(true);
}
static void wp_del_cancel_cb(lv_event_t *e)
{
    (void)e;
    os_modal_close();
}

static void wp_delete_cb(lv_event_t *e)
{
    (void)e;
    const mesh_wp_t *w = mesh_wps_find(s_wp);
    if (w == NULL) {
        return;
    }
    char title[96];
    char ch[48];
    char sub[300];
    char who[64];
    lv_obj_t *card = os_modal_open(OS_MODAL_SHEET);
    snprintf(title, sizeof title, M(M_WP_DEL_TITLE), w->name);
    lv_obj_t *h = lv_label_create(card);
    lv_label_set_text(h, title);
    lv_label_set_long_mode(h, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(h, LV_PCT(100));
    lv_obj_set_style_text_font(h, &aether_font_32, LV_PART_MAIN);

    big_button(card, M(M_WP_DEL_ME), 0x30363d, 0xe6edf3, wp_del_me_cb, NULL);
    modal_caption(card, M(M_WP_DEL_ME_SUB));

    const bool can = !w->local_only && !w->dm_node && mesh_wp_can_modify(w, s_cfg.node_num);
    lv_obj_t *all = big_button(card, M(M_WP_DEL_ALL), can ? 0x8b2c31 : 0x30363d, can ? 0xffffff : 0x6e7681,
        can ? wp_del_all_cb : NULL, NULL);
    if (!can) {
        lv_obj_add_state(all, LV_STATE_DISABLED);
    }
    chan_name(w->channel, ch, sizeof ch);
    if (can) {
        snprintf(sub, sizeof sub, M(M_WP_DEL_ALL_SUB), ch);
    } else {
        snprintf(sub, sizeof sub, M(M_WP_DEL_LOCKED), node_label(w->locked_to, who, sizeof who));
    }
    modal_caption(card, sub);
    big_button(card, M(M_WP_CANCEL), 0x0d1117, 0xe6edf3, wp_del_cancel_cb, NULL);
}

/* ---- the editor ---------------------------------------------------------- */

/* Why a private send was refused, in words. */
static const char *wp_direct_error(svc_mesh_tx_t r)
{
    switch (r) {
    case SVC_MESH_TX_NO_SUCH:
        return M(M_WP_ERR_GONE);
    case SVC_MESH_TX_NO_CHAT:
        return M(M_WP_ERR_NOCHAT);
    case SVC_MESH_TX_UNMESSAGEABLE:
        return M(M_DM_UNMESSAGEABLE);
    case SVC_MESH_TX_NO_KEY:
        return M(M_DM_WAITKEY);
    default:
        return wp_tx_error(r);
    }
}

static mesh_wp_t s_e;                  /* the working copy */
static bool s_e_new;
static int s_e_exp;              /* 0..3 = 1h 8h 24h 7d, 4 = never, -1 = as it was */
static bool s_e_map_origin;
static uint32_t s_e_dm;               /* 0 = a channel, else the node it goes to privately */
static lv_obj_t *s_e_lock_row;
static lv_obj_t *s_e_root, *s_e_name, *s_e_desc, *s_e_name_cnt, *s_e_desc_cnt;
static lv_obj_t *s_e_icon_img, *s_e_icon_btn, *s_e_chan_lbl, *s_e_priv, *s_e_err;
static lv_obj_t *s_e_send_lbl, *s_e_lock_sw, *s_e_chip[5], *s_e_exp_note;
static lv_obj_t *s_e_shape, *s_e_radius, *s_e_radius_row, *s_e_corners;
static int s_e_corner; /* 0 = centre, 1 = first corner, 2 = opposite */
static lv_timer_t *s_e_save_timer;
static uint32_t s_e_save_token;

static const uint32_t EXP_SECS[4] = {3600u, 28800u, 86400u, 604800u};
static const char *const EXP_LBL[4] = {"1 h", "8 h", "24 h", "7 d"};

static bool e_back(void)
{
    return s_e_map_origin && app_maps_return();
}

static void e_counters(void)
{
    char b[24];
    if (s_e_name_cnt) {
        snprintf(
            b, sizeof b, "%u/%u", (unsigned)strlen(lv_textarea_get_text(s_e_name)), MESH_WP_NAME_MAX - 1);
        lv_label_set_text(s_e_name_cnt, b);
    }
    if (s_e_desc_cnt) {
        snprintf(
            b, sizeof b, "%u/%u", (unsigned)strlen(lv_textarea_get_text(s_e_desc)), MESH_WP_DESC_MAX - 1);
        lv_label_set_text(s_e_desc_cnt, b);
    }
}

/* THE LIMITS ARE IN BYTES, as the protocol has them (30 and 100): a name with an
 * emoji in it has fewer than 30 characters, and a text area that counted
 * characters would let one through that the schema cannot carry. */
static void e_text_cb(lv_event_t *e)
{
    lv_obj_t *ta = lv_event_get_target(e);
    const size_t cap = ta == s_e_name ? MESH_WP_NAME_MAX - 1 : MESH_WP_DESC_MAX - 1;
    const char *t = lv_textarea_get_text(ta);
    size_t n = strlen(t);
    if (n > cap) {
        char cut[MESH_WP_DESC_MAX + 8];
        n = cap;
        while (n && ((unsigned char)t[n] & 0xC0u) == 0x80u) {
            n--;
        }
        memcpy(cut, t, n);
        cut[n] = '\0';
        lv_textarea_set_text(ta, cut);
    }
    e_counters();
}

static void e_icon_sync(void)
{
    if (s_e_icon_img) {
        lv_image_set_src(s_e_icon_img, emoji_image(wp_glyph(s_e.icon), true));
        lv_image_set_scale(s_e_icon_img, 384);
    }
}

/* What depends on the channel: the button, the send label and the warning that
 * says who will see the pin -- and, when our own position broadcast is coarse,
 * that this pin is not. */
static void e_sync(void)
{
    char ch[80];
    char text[360];
    char who[64];
    if (s_e.local_only) {
        snprintf(ch, sizeof ch, "%s", G(G_LOCAL_DEST));
    } else if (s_e_dm) {
        node_label(s_e_dm, who, sizeof who);
        snprintf(ch, sizeof ch, "%s \xC2\xB7 %s", who, M(M_DIRECTS));
    } else {
        chan_name(s_e.channel, ch, sizeof ch);
    }
    if (s_e_chan_lbl) {
        lv_label_set_text(s_e_chan_lbl, ch);
    }
    if (s_e_send_lbl) {
        /* Editing SAVES: the destination was chosen when it was created. */
        if (s_e.local_only) {
            snprintf(text, sizeof text, "%s", G(G_LOCAL));
        } else if (!s_e_new) {
            snprintf(text, sizeof text, "%s", M(M_WP_SAVE));
        } else {
            snprintf(text, sizeof text, s_e_dm ? M(M_WP_SEND_TO) : M(M_WP_SEND), s_e_dm ? who : ch);
        }
        lv_label_set_text(s_e_send_lbl, text);
    }
    /* A lock is about who may change a pin later, which only means something for
     * one out on a channel. */
    if (s_e_lock_row) {
        lv_obj_set_hidden(s_e_lock_row, s_e_dm != 0 || s_e.local_only);
    }
    if (s_e_priv) {
        if (s_e.local_only) {
            snprintf(text, sizeof text, "%s", G(G_LOCAL_NOTE));
        } else if (s_e_dm) {
            snprintf(text, sizeof text, M(M_WP_PRIVACY_DM), who);
        } else {
            snprintf(text, sizeof text, M(M_WP_PRIVACY), ch);
            const uint8_t position_bits = mesh_config_position_precision(&s_cfg, s_e.channel);
            if (position_bits && position_bits < MESH_POS_PRECISION_EXACT) {
                char coarse[24];
                char second[160];
                svc_mesh_fmt_distance(
                    coarse, sizeof coarse, (uint32_t)(mesh_position_bucket_cm(position_bits) / 100u));
                snprintf(second, sizeof second, M(M_WP_PRIVACY2), coarse);
                strncat(text, "\n", sizeof text - strlen(text) - 1);
                strncat(text, second, sizeof text - strlen(text) - 1);
            }
        }
        lv_label_set_text(s_e_priv, text);
    }
}

static void e_chips_sync(void)
{
    const bool clock = mesh_wp_clock_ok(now_s());
    for (int i = 0; i < 5; i++) {
        if (!s_e_chip[i]) {
            continue;
        }
        const bool on = (i == s_e_exp);
        const bool usable = clock || i == 4;
        lv_obj_set_style_bg_color(s_e_chip[i], lv_color_hex(on ? 0x1f6feb : 0x21262d), LV_PART_MAIN);
        lv_obj_set_style_opa(s_e_chip[i], usable ? LV_OPA_COVER : LV_OPA_40, LV_PART_MAIN);
    }
    if (s_e_exp_note) {
        char t[96] = "";
        if (!clock) {
            snprintf(t, sizeof t, "%s", M(M_WP_NOCLOCK));
        } else if (s_e_exp < 0) {
            char x[64];
            svc_mesh_fmt_expiry(x, sizeof x, s_e.expire_s, now_s());
            snprintf(t, sizeof t, "%s (%s)", x, M(M_WP_UNCHANGED));
        }
        lv_label_set_text(s_e_exp_note, t);
        lv_obj_set_hidden(s_e_exp_note, t[0] == '\0');
    }
}

static void e_chip_cb(lv_event_t *e)
{
    const int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i != 4 && !mesh_wp_clock_ok(now_s())) {
        return;   /* a duration needs a clock */
    }
    s_e_exp = i;
    e_chips_sync();
}

static void e_icon_pick_cb(lv_event_t *e)
{
    s_e.icon = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    os_modal_close();
    e_icon_sync();
}

static void e_icon_cb(lv_event_t *e)
{
    (void)e;
    lv_obj_t *card = os_modal_open(OS_MODAL_SHEET);
    lv_obj_t *h = lv_label_create(card);
    lv_label_set_text(h, M(M_WP_ICON));
    lv_obj_set_style_text_color(h, lv_color_hex(0x6b7480), LV_PART_MAIN);
    lv_obj_set_style_align(h, LV_ALIGN_CENTER, LV_PART_MAIN);

    lv_obj_t *grid = lv_obj_create(card);
    lv_obj_remove_style_all(grid);
    lv_obj_set_width(grid, LV_PCT(100));
    lv_obj_set_height(grid, lv_display_get_vertical_resolution(NULL) * 55 / 100);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(grid, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_column(grid, 8, LV_PART_MAIN);
    lv_obj_set_scroll_dir(grid, LV_DIR_VER);

    /* Both keyboard pages: the set this device can draw, and nothing it cannot. */
    const uint32_t cur = wp_glyph(s_e.icon);
    for (int page = 0; page < 2; page++) {
        const char *const *pal = page ? aether_emoji_palette2 : aether_emoji_palette;
        const int n = page ? aether_emoji_palette2_len : aether_emoji_palette_len;
        for (int i = 0; i < n; i++) {
            const uint32_t cp = utf8_first(pal[i]);
            if (!emoji_image(cp, true)) {
                continue;
            }
            lv_obj_t *b = lv_button_create(grid);
            lv_obj_set_size(b, 88, 88);
            lv_obj_set_style_bg_color(b, lv_color_hex(cp == cur ? 0x1f6feb : 0x21262d), LV_PART_MAIN);
            lv_obj_set_style_radius(b, 12, LV_PART_MAIN);
            lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
            lv_obj_add_event_cb(b, e_icon_pick_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)cp);
            lv_obj_t *img = wp_icon_image(b, cp, 40);
            lv_obj_center(img);
        }
    }
}

static void e_chan_pick_cb(lv_event_t *e)
{
    s_e.channel = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
    s_e.local_only = false;
    s_e_dm = 0;
    os_modal_close();
    e_sync();
}

static void e_dm_pick_cb(lv_event_t *e)
{
    s_e_dm = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    s_e.local_only = false;
    os_modal_close();
    e_sync();
}

/* WHERE IT GOES: a channel, or -- for a NEW pin -- one of the direct chats that
 * already exist. A private pin never touches a channel. An existing pin stays on
 * channels: its copy out there would otherwise be left saying something the
 * local one no longer does. */
static void e_local_cb(lv_event_t *e)
{
    (void)e;
    s_e.local_only = true;
    s_e_dm = 0;
    os_modal_close();
    e_sync();
}

static void e_chan_cb(lv_event_t *e)
{
    (void)e;
    /* Editing resends to where it went the first time: there is nothing to pick. */
    if (!s_e_new) {
        return;
    }
    int enabled = 0;
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        if (s_cfg.channels[i].enabled) {
            enabled++;
        }
    }
    uint32_t nodes[SHARE_CHATS_MAX];
    uint32_t last[SHARE_CHATS_MAX];
    const int chats = s_e_new ? direct_chats(nodes, last, SHARE_CHATS_MAX) : 0;

    lv_obj_t *card = os_modal_open(OS_MODAL_SHEET);
    lv_obj_t *h = lv_label_create(card);
    lv_label_set_text(h, M(M_WP_DEST));
    lv_obj_set_style_text_color(h, lv_color_hex(0x6b7480), LV_PART_MAIN);
    lv_obj_set_style_align(h, LV_ALIGN_CENTER, LV_PART_MAIN);

    lv_obj_t *list = lv_obj_create(card);
    lv_obj_remove_style_all(list);
    lv_obj_set_width(list, LV_PCT(100));
    lv_obj_set_height(list, LV_SIZE_CONTENT);
    lv_obj_set_style_max_height(list, lv_display_get_vertical_resolution(NULL) * 60 / 100, LV_PART_MAIN);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list, 8, LV_PART_MAIN);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);

    big_button(list, G(G_LOCAL_DEST), s_e.local_only ? 0x1f6feb : 0x21262d, 0xe6edf3, e_local_cb, NULL);
    if (enabled > 0) {
        modal_caption(list, M(M_CHANNELS));
    }
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        if (!s_cfg.channels[i].enabled) {
            continue;
        }
        char ch[48];
        chan_name((uint8_t)i, ch, sizeof ch);
        big_button(list, ch, (!s_e.local_only && !s_e_dm && i == s_e.channel) ? 0x1f6feb : 0x21262d, 0xe6edf3,
            e_chan_pick_cb, (void *)(uintptr_t)i);
    }
    if (chats > 0) {
        modal_caption(list, M(M_DIRECTS));
    }
    for (int i = 0; i < chats; i++) {
        char who[64];
        char age[40];
        char sub[100];
        node_label(nodes[i], who, sizeof who);
        const uint32_t now = now_s();
        age[0] = '\0';
        if (last[i] && now >= last[i]) {
            svc_mesh_fmt_age(age, sizeof age, now - last[i]);
        }
        snprintf(sub, sizeof sub, M(M_WP_LAST_MSG), age);
        lv_obj_t *b = lv_button_create(list);
        lv_obj_set_size(b, LV_PCT(100), OS_ROW_MIN);
        lv_obj_set_style_bg_color(b, lv_color_hex(s_e_dm == nodes[i] ? 0x1f6feb : 0x21262d), LV_PART_MAIN);
        lv_obj_set_style_radius(b, 10, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
        lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
        lv_obj_add_event_cb(b, e_dm_pick_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)nodes[i]);
        lv_obj_t *a = lv_label_create(b);
        lv_label_set_text(a, who);
        lv_obj_set_style_text_font(a, &aether_font_26, LV_PART_MAIN);
        lv_obj_t *c = lv_label_create(b);
        lv_label_set_text(c, sub);
        lv_obj_set_style_text_font(c, &aether_font_20, LV_PART_MAIN);
        lv_obj_set_style_text_color(c, lv_color_hex(0xaab6c4), LV_PART_MAIN);
    }
}

static void e_complete(const mesh_wp_t *saved)
{
    const mesh_wp_t w = *saved;
    if (s_e_new) {
        app_maps_waypoint_created();
    }
    /* Sent: from the map, land back on it with the new pin chosen; from the list
     * or a detail, just go back. */
    if (s_e_map_origin) {
        app_maps_focus_waypoint(w.id, w.lat / 1e7, w.lon / 1e7);
        os_app_open("maps");
    } else {
        os_view_pop();
    }
}

static void e_save_tick(lv_timer_t *timer)
{
    svc_mesh_tx_t result;
    mesh_wp_t saved;
    if (!svc_mesh_geofence_save_result(s_e_save_token, &result, &saved)) {
        return;
    }
    lv_timer_delete(timer);
    s_e_save_timer = NULL;
    s_e_save_token = 0;
    if (s_e_send_lbl) {
        lv_obj_remove_state(lv_obj_get_parent(s_e_send_lbl), LV_STATE_DISABLED);
    }
    if (result != SVC_MESH_TX_OK) {
        lv_label_set_text(s_e_err, G(G_SAVE_ERROR));
        lv_obj_set_hidden(s_e_err, false);
    } else {
        e_complete(&saved);
    }
}

static void e_send_cb(lv_event_t *e)
{
    (void)e;
    const char *name = lv_textarea_get_text(s_e_name);
    if (name == NULL || name[0] == '\0') {
        lv_label_set_text(s_e_err, M(M_WP_ERR_NAME));
        lv_obj_set_hidden(s_e_err, false);
        return;
    }
    mesh_wp_t w = s_e;
    if (s_e_radius && w.radius_m) {
        const char *radius = lv_textarea_get_text(s_e_radius);
        char *end;
        const unsigned long value = strtoul(radius, &end, 10);
        if (!radius[0] || *end || value < 1 || (value > 100000 && (s_e_new || value != s_e.radius_m))) {
            lv_label_set_text(s_e_err, G(G_RECT_INVALID));
            lv_obj_set_hidden(s_e_err, false);
            return;
        }
        w.radius_m = (uint32_t)value;
    }
    snprintf(w.name, sizeof w.name, "%s", name);
    snprintf(w.desc, sizeof w.desc, "%s", lv_textarea_get_text(s_e_desc));
    const uint32_t now = now_s();
    if (s_e_exp >= 0 && s_e_exp < 4) {
        w.expire_s = now + EXP_SECS[s_e_exp];
    } else if (s_e_exp == 4) {
        w.expire_s = 0;
    }
    if (lv_obj_has_state(s_e_lock_sw, LV_STATE_CHECKED)) {
        if (s_cfg.node_num) {
            w.locked_to = s_cfg.node_num;
        } else {
            w.locked_to = 1u;
        }
    } else {
        w.locked_to = 0;
    }

    if (w.local_only) {
        if (s_e_save_timer) {
            return;
        }
        s_e_save_token = svc_mesh_geofence_save_request(&w, 0, 0, MESH_GF_BOTH);
        lv_label_set_text(s_e_err, G(s_e_save_token ? G_SAVING : G_SAVE_ERROR));
        lv_obj_set_hidden(s_e_err, false);
        if (s_e_save_token) {
            lv_obj_add_state(lv_obj_get_parent(s_e_send_lbl), LV_STATE_DISABLED);
            s_e_save_timer = lv_timer_create(e_save_tick, 100, NULL);
        }
        return;
    }
    const svc_mesh_tx_t r = s_e_dm ? svc_mesh_waypoint_send_to(&w, s_e_dm) : svc_mesh_waypoint_send(&w);
    if (r != SVC_MESH_TX_OK) {
        lv_label_set_text(s_e_err, wp_direct_error(r));
        lv_obj_set_hidden(s_e_err, false);
        return;
    }
    e_complete(&w);
}

static void e_cancel_cb(lv_event_t *e)
{
    (void)e;
    os_view_pop();
}

static void e_kb_cb(int32_t height)
{
    if (s_e_root == NULL) {
        return;
    }
    int32_t pad = 0;
    if (height > 0) {
        lv_area_t a;
        lv_obj_get_coords(s_e_root, &a);
        pad = a.y2 - (lv_display_get_vertical_resolution(NULL) - height);
        if (pad < 0) {
            pad = 0;
        }
    }
    lv_obj_set_style_pad_bottom(s_e_root, 10 + pad, LV_PART_MAIN);
    lv_obj_update_layout(s_e_root);
}

static void e_gone(lv_event_t *e)
{
    (void)e;
    os_input_set_kb_cb(NULL);
    if (s_e_save_timer) {
        lv_timer_delete(s_e_save_timer);
    }
    s_e_save_timer = NULL;
    s_e_save_token = 0;
    s_e_root = s_e_name = s_e_desc = s_e_name_cnt = s_e_desc_cnt = NULL;
    s_e_icon_img = s_e_icon_btn = s_e_chan_lbl = s_e_priv = s_e_err = s_e_send_lbl = NULL;
    s_e_lock_sw = s_e_exp_note = s_e_lock_row = NULL;
    s_e_shape = s_e_radius = s_e_radius_row = s_e_corners = NULL;
    for (int i = 0; i < 5; i++) {
        s_e_chip[i] = NULL;
    }
}

/* A caption row: the field's name on the left, its byte count on the right. */
static lv_obj_t *e_caption(lv_obj_t *parent, const char *text, lv_obj_t **counter)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(row, false);
    lv_obj_t *l = lv_label_create(row);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(0x8a949e), LV_PART_MAIN);
    if (counter) {
        *counter = lv_label_create(row);
        lv_obj_set_style_text_font(*counter, &aether_font_20, LV_PART_MAIN);
        lv_obj_set_style_text_color(*counter, lv_color_hex(0x8a949e), LV_PART_MAIN);
    }
    return row;
}

static lv_obj_t *e_textarea(lv_obj_t *parent, const char *text, const char *placeholder)
{
    lv_obj_t *ta = lv_textarea_create(parent);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_placeholder_text(ta, placeholder);
    lv_textarea_set_text(ta, text);
    lv_obj_set_height(ta, OS_ROW_MIN);
    lv_obj_add_event_cb(ta, e_text_cb, LV_EVENT_VALUE_CHANGED, NULL);
    os_input_bind(ta);
    os_input_set_autocap(ta, true);
    return ta;
}

/* One column of the landscape form. */
static lv_obj_t *e_column(lv_obj_t *parent)
{
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_remove_style_all(c);
    lv_obj_set_width(c, 0);
    lv_obj_set_flex_grow(c, 1);
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c, 10, LV_PART_MAIN);
    lv_obj_set_scrollable(c, false);
    return c;
}

static lv_obj_t *zone_dropdown(lv_obj_t *parent)
{
    lv_obj_t *dd = lv_dropdown_create(parent);
    lv_obj_set_style_text_font(dd, &aether_font_26, 0);
    lv_obj_t *list = lv_dropdown_get_list(dd);
    lv_obj_set_style_text_font(list, &aether_font_26, 0);
    lv_obj_set_style_text_font(list, &aether_font_26, LV_PART_SELECTED);
    lv_obj_set_style_text_line_space(list, OS_ROW_MIN - aether_font_26.line_height, 0);
    lv_obj_set_style_text_line_space(list, OS_ROW_MIN - aether_font_26.line_height, LV_PART_SELECTED);
    return dd;
}

static void wp_editor_create(lv_obj_t *view);

static void e_location_done(bool accepted, double lat, double lon)
{
    if (accepted) {
        const int32_t la = (int32_t)llround(lat * 1e7);
        const int32_t lo = (int32_t)llround(lon * 1e7);
        if (!s_e_corner) {
            s_e.lat = la;
            s_e.lon = lo;
        } else {
            mesh_box_t *b = &s_e.box;
            const int32_t other_lat = s_e_corner == 1 ? b->north : b->south;
            const int32_t other_lon = s_e_corner == 1 ? b->east : b->west;
            b->south = la < other_lat ? la : other_lat;
            b->north = la > other_lat ? la : other_lat;
            b->west = lo < other_lon ? lo : other_lon;
            b->east = lo > other_lon ? lo : other_lon;
            if (!s_e.radius_m) {
                s_e.lat = (int32_t)(((int64_t)b->south + b->north) / 2);
                s_e.lon = (int32_t)(((int64_t)b->west + b->east) / 2);
            }
        }
    }
    os_app_open("meshtastic");
    if (strcmp(os_app_current(), "meshtastic") != 0) {
        return;
    }
    const os_view_t view = {.on_create = wp_editor_create, .on_back = e_back};
    os_view_push(&view);
}

static void e_adjust_cb(lv_event_t *event)
{
    s_e_corner = (int)(intptr_t)lv_event_get_user_data(event);
    snprintf(s_e.name, sizeof s_e.name, "%s", lv_textarea_get_text(s_e_name));
    snprintf(s_e.desc, sizeof s_e.desc, "%s", lv_textarea_get_text(s_e_desc));
    if (lv_obj_has_state(s_e_lock_sw, LV_STATE_CHECKED)) {
        if (s_cfg.node_num) {
            s_e.locked_to = s_cfg.node_num;
        } else {
            s_e.locked_to = 1u;
        }
    } else {
        s_e.locked_to = 0;
    }
    os_input_hide();
    if (s_e_radius && s_e.radius_m) {
        const unsigned long radius = strtoul(lv_textarea_get_text(s_e_radius), NULL, 10);
        if (radius >= 1 && radius <= 100000) {
            s_e.radius_m = (uint32_t)radius;
        }
    }
    double lat;
    if (s_e_corner == 1) {
        lat = s_e.box.south / 1e7;
    } else if (s_e_corner == 2) {
        lat = s_e.box.north / 1e7;
    } else {
        lat = s_e.lat / 1e7;
    }
    double lon;
    if (s_e_corner == 1) {
        lon = s_e.box.west / 1e7;
    } else if (s_e_corner == 2) {
        lon = s_e.box.east / 1e7;
    } else {
        lon = s_e.lon / 1e7;
    }
    app_maps_pick_area(&s_e, s_e_corner, lat, lon, e_location_done);
}

static void e_shape_cb(lv_event_t *event)
{
    const uint32_t shape = lv_dropdown_get_selected(lv_event_get_target(event));
    s_e.has_box = shape == 2 || shape == 3;
    s_e.box_only = false;
    if (shape == 1 || shape == 3) {
        if (s_e.radius_m) {
            s_e.radius_m = s_e.radius_m;
        } else {
            s_e.radius_m = 250;
        }
    } else {
        s_e.radius_m = 0;
    }
    if (s_e.has_box && s_e.box.south == s_e.box.north) {
        s_e.box = (mesh_box_t){s_e.lon - 25000, s_e.lat - 25000, s_e.lon + 25000, s_e.lat + 25000};
        if (s_e.box.south < -900000000) {
            s_e.box.south = -900000000;
        }
        if (s_e.box.north > 900000000) {
            s_e.box.north = 900000000;
        }
        if (s_e.box.west < -1800000000) {
            s_e.box.west = -1800000000;
        }
        if (s_e.box.east > 1800000000) {
            s_e.box.east = 1800000000;
        }
    }
    lv_obj_set_hidden(s_e_radius_row, !s_e.radius_m);
    lv_obj_set_hidden(s_e_corners, !s_e.has_box);
}

static void wp_editor_create(lv_obj_t *view)
{
    lv_obj_add_event_cb(view, e_gone, LV_EVENT_DELETE, NULL);
    lv_obj_t *root = frame(view, SEC_PINS, false);
    s_e_root = root;
    os_input_set_kb_cb(e_kb_cb);
    lv_obj_set_style_pad_row(root, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(root, 10, LV_PART_MAIN);

    view_title(root, s_e_new ? M(M_WP_TITLE_NEW) : M(M_WP_TITLE_EDIT));

    /* THE FORM SCROLLS, THE SEND BAR DOES NOT -- the thread's arrangement, and
     * for the same reason: the keyboard takes half the screen. */
    lv_obj_t *form = lv_obj_create(root);
    lv_obj_remove_style_all(form);
    lv_obj_set_width(form, LV_PCT(100));
    lv_obj_set_flex_grow(form, 1);
    lv_obj_set_flex_flow(form, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(form, 10, LV_PART_MAIN);
    lv_obj_set_scroll_dir(form, LV_DIR_VER);

    /* Portrait is one column; landscape is two, as approved in the mock -- the
     * height is the scarce axis on its side, and one column would leave a
     * postage stamp of form above the send bar. */
    lv_obj_update_layout(root);
    const bool wide = lv_obj_get_width(root) > lv_obj_get_height(root);
    lv_obj_t *colA = form;
    lv_obj_t *colB = form;
    if (wide) {
        lv_obj_set_flex_flow(form, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(form, 16, LV_PART_MAIN);
        colA = e_column(form);
        colB = e_column(form);
    }

    e_caption(colA, M(M_WP_NAME), &s_e_name_cnt);
    lv_obj_t *nrow = lv_obj_create(colA);
    lv_obj_remove_style_all(nrow);
    lv_obj_set_size(nrow, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_flex_flow(nrow, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(nrow, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(nrow, 12, LV_PART_MAIN);
    lv_obj_set_scrollable(nrow, false);
    s_e_icon_btn = lv_button_create(nrow);
    lv_obj_set_size(s_e_icon_btn, OS_ROW_MIN, OS_ROW_MIN);
    lv_obj_set_style_bg_color(s_e_icon_btn, lv_color_hex(0x0d1117), LV_PART_MAIN);
    lv_obj_set_style_border_color(s_e_icon_btn, lv_color_hex(0x30363d), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_e_icon_btn, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(s_e_icon_btn, 12, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(s_e_icon_btn, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(s_e_icon_btn, e_icon_cb, LV_EVENT_CLICKED, NULL);
    s_e_icon_img = wp_icon_image(s_e_icon_btn, s_e.icon, 42);
    lv_obj_center(s_e_icon_img);
    s_e_name = e_textarea(nrow, s_e.name, M(M_WP_NAME));
    lv_obj_set_width(s_e_name, 0);
    lv_obj_set_flex_grow(s_e_name, 1);

    e_caption(colA, M(M_WP_DESC), &s_e_desc_cnt);
    s_e_desc = e_textarea(colA, s_e.desc, M(M_WP_DESC));
    lv_obj_set_width(s_e_desc, LV_PCT(100));

    lv_obj_set_style_pad_row(colA, OS_TOUCH_GAP, 0);
    e_caption(colA, G(G_SHAPE), NULL);
    s_e_shape = zone_dropdown(colA);
    char shapes[220];
    snprintf(shapes, sizeof shapes, "%s\n%s\n%s%s%s", G(G_POINT), G(G_CIRCLE), G(G_BOX),
        s_e.radius_m && s_e.has_box ? "\n" : "", s_e.radius_m && s_e.has_box ? G(G_COMBINED) : "");
    lv_dropdown_set_options(s_e_shape, shapes);
    lv_obj_set_size(s_e_shape, LV_PCT(100), OS_ROW_MIN);
    uint32_t shape;
    if (s_e.has_box) {
        if (s_e.radius_m) {
            shape = 3;
        } else {
            shape = 2;
        }
    } else if (s_e.radius_m) {
        shape = 1;
    } else {
        shape = 0;
    }
    lv_dropdown_set_selected(s_e_shape, shape);
    lv_obj_add_event_cb(s_e_shape, e_shape_cb, LV_EVENT_VALUE_CHANGED, NULL);
    s_e_radius_row = e_column(colA);
    lv_obj_set_width(s_e_radius_row, LV_PCT(100));
    lv_obj_set_flex_grow(s_e_radius_row, 0);
    e_caption(s_e_radius_row, G(G_RADIUS), NULL);
    char radius[16];
    snprintf(radius, sizeof radius, "%u", (unsigned)(s_e.radius_m ? s_e.radius_m : 250));
    s_e_radius = lv_textarea_create(s_e_radius_row);
    lv_textarea_set_one_line(s_e_radius, true);
    lv_textarea_set_text(s_e_radius, radius);
    lv_obj_set_size(s_e_radius, LV_PCT(100), OS_ROW_MIN);
    os_input_bind_number(s_e_radius);
    lv_obj_set_hidden(s_e_radius_row, !s_e.radius_m);
    s_e_corners = e_column(colA);
    lv_obj_set_style_pad_row(s_e_corners, OS_TOUCH_GAP, 0);
    lv_obj_set_width(s_e_corners, LV_PCT(100));
    lv_obj_set_flex_grow(s_e_corners, 0);
    big_button(s_e_corners, G(G_SW), 0x30363d, 0xe6edf3, e_adjust_cb, (void *)1);
    big_button(s_e_corners, G(G_NE), 0x30363d, 0xe6edf3, e_adjust_cb, (void *)2);
    lv_obj_set_hidden(s_e_corners, !s_e.has_box);

    /* Geometry edits keep the shared id and the original destination. */
    lv_obj_t *pos = row_card(colA);
    lv_obj_set_clickable(pos, false);
    char pv[64];
    snprintf(pv, sizeof pv, "%.5f  %.5f", s_e.lat / 1e7, s_e.lon / 1e7);
    line(pos, pv, 0xe6edf3);
    big_button(colA, M(M_WP_ADJUST), 0x30363d, 0xe6edf3, e_adjust_cb, NULL);

    e_caption(colB, M(M_WP_EXPIRES), NULL);
    lv_obj_t *chips = lv_obj_create(colB);
    lv_obj_remove_style_all(chips);
    lv_obj_set_size(chips, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_flex_flow(chips, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(chips, 8, LV_PART_MAIN);
    lv_obj_set_scrollable(chips, false);
    for (int i = 0; i < 5; i++) {
        s_e_chip[i] = lv_button_create(chips);
        lv_obj_set_height(s_e_chip[i], OS_ROW_MIN);
        lv_obj_set_width(s_e_chip[i], 0);
        lv_obj_set_flex_grow(s_e_chip[i], 1);
        lv_obj_set_style_radius(s_e_chip[i], 14, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(s_e_chip[i], 0, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(s_e_chip[i], 4, LV_PART_MAIN);
        lv_obj_add_event_cb(s_e_chip[i], e_chip_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *l = lv_label_create(s_e_chip[i]);
        lv_label_set_text(l, i < 4 ? EXP_LBL[i] : M(M_WP_NEVER));
        lv_obj_center(l);
    }
    s_e_exp_note = lv_label_create(colB);
    lv_obj_set_width(s_e_exp_note, LV_PCT(100));
    lv_label_set_long_mode(s_e_exp_note, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(s_e_exp_note, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_e_exp_note, lv_color_hex(0x8a949e), LV_PART_MAIN);

    e_caption(colB, G(G_DESTINATION), NULL);
    lv_obj_t *cb = lv_button_create(colB);
    lv_obj_set_size(cb, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_bg_color(cb, lv_color_hex(0x0d1117), LV_PART_MAIN);
    lv_obj_set_style_border_color(cb, lv_color_hex(0x30363d), LV_PART_MAIN);
    lv_obj_set_style_border_width(cb, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(cb, 12, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(cb, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(cb, e_chan_cb, LV_EVENT_CLICKED, NULL);
    s_e_chan_lbl = lv_label_create(cb);
    lv_obj_align(s_e_chan_lbl, LV_ALIGN_LEFT_MID, 8, 0);

    lv_obj_t *lock = row_card(colB);
    s_e_lock_row = lock;
    lv_obj_set_clickable(lock, false);
    lv_obj_set_flex_flow(lock, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(lock, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *lt = lv_obj_create(lock);
    lv_obj_remove_style_all(lt);
    lv_obj_set_width(lt, 0);
    lv_obj_set_flex_grow(lt, 1);
    lv_obj_set_height(lt, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(lt, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(lt, false);
    line(lt, M(M_WP_LOCK_SW), 0xe6edf3);
    lv_obj_t *ls = line(lt, M(M_WP_LOCK_SUB), 0x8a949e);
    lv_label_set_long_mode(ls, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(ls, &aether_font_20, LV_PART_MAIN);
    s_e_lock_sw = lv_switch_create(lock);
    lv_obj_set_size(s_e_lock_sw, 64, 36);
    if (s_e.locked_to) {
        lv_obj_add_state(s_e_lock_sw, LV_STATE_CHECKED);
    }

    s_e_priv = lv_label_create(colB);
    lv_obj_set_width(s_e_priv, LV_PCT(100));
    lv_label_set_long_mode(s_e_priv, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(s_e_priv, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_e_priv, lv_color_hex(0xf0c869), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_e_priv, lv_color_hex(0x2a2110), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_e_priv, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_e_priv, lv_color_hex(0x9e6a03), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_e_priv, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(s_e_priv, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_e_priv, 12, LV_PART_MAIN);

    /* The send bar. */
    lv_obj_t *bar = lv_obj_create(root);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(bar, 6, LV_PART_MAIN);
    lv_obj_set_scrollable(bar, false);
    s_e_err = lv_label_create(bar);
    lv_obj_set_style_text_font(s_e_err, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_e_err, lv_color_hex(0xf85149), LV_PART_MAIN);
    lv_obj_set_hidden(s_e_err, true);
    if (s_e_new) {
        lv_obj_t *send = big_button(bar, "", 0x1f6feb, 0xffffff, e_send_cb, NULL);
        s_e_send_lbl = lv_obj_get_child(send, 0);
    } else {
        /* EDITING: Cancel and Save, side by side. Cancel leaves without touching
         * the pin or the air; Save stores it and resends it where it went. */
        lv_obj_t *row = lv_obj_create(bar);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, LV_PCT(100), OS_ROW_MIN);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(row, 12, LV_PART_MAIN);
        lv_obj_set_scrollable(row, false);
        lv_obj_t *cancel = big_button(row, M(M_WP_CANCEL), 0x30363d, 0xe6edf3, e_cancel_cb, NULL);
        lv_obj_set_width(cancel, 0);
        lv_obj_set_flex_grow(cancel, 1);
        lv_obj_t *save = big_button(row, "", 0x1f6feb, 0xffffff, e_send_cb, NULL);
        lv_obj_set_width(save, 0);
        lv_obj_set_flex_grow(save, 1);
        s_e_send_lbl = lv_obj_get_child(save, 0);
    }

    e_counters();
    e_icon_sync();
    e_chips_sync();
    e_sync();
}

static void e_defaults(void)
{
    memset(&s_e, 0, sizeof s_e);
    s_e.local_only = true;
    s_e.alerts = MESH_GF_DEFAULT;
    s_e.profile = mesh_config_profile_id(&s_cfg);
    s_e_dm = 0;
    /* First enabled channel, which is the primary in every configuration we ship. */
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        if (s_cfg.channels[i].enabled) {
            s_e.channel = (uint8_t)i;
            break;
        }
    }
    s_e_exp = mesh_wp_clock_ok(now_s()) ? 1 : 4;     /* 8 h, or never without a clock */
}

static void wp_edit_open_new(int32_t lat, int32_t lon, bool map_origin)
{
    mesh_config_load(&s_cfg);
    e_defaults();
    s_e_new = true;
    s_e_map_origin = map_origin;
    s_e.lat = lat;
    s_e.lon = lon;
    const os_view_t v = {.on_create = wp_editor_create, .on_back = e_back};
    os_view_push(&v);
}

static void wp_edit_open_existing(uint32_t id)
{
    const mesh_wp_t *w = mesh_wps_find(id);
    if (w == NULL || !mesh_wp_can_modify(w, s_cfg.node_num)) {
        return;
    }
    mesh_config_load(&s_cfg);
    s_e = *w;
    s_e_new = false;
    s_e_exp = -1;                                  /* keep its expiry unless one is chosen */
    s_e_dm = w->dm_node;                           /* resend to where it went the first time */
    s_e_map_origin = false;
    const os_view_t v = {.on_create = wp_editor_create};
    os_view_push(&v);
}

static void wp_edit_cb(lv_event_t *e)
{
    (void)e;
    wp_edit_open_existing(s_wp);
}

/* ---- sharing a waypoint in a direct chat -------------------------------- */

/* The direct conversations we can actually send to: they already exist (a share
 * is never how one starts), and we hold the other node's key. Newest first. */
static int direct_chats(uint32_t *nodes, uint32_t *last_s, int cap)
{
    int n = 0;
    for (int i = mesh_msgs_count() - 1; i >= 0 && n < cap; i--) {
        const mesh_hist_t *m = mesh_msgs_at(i);
        if (!m || !m->conv.dm || m->conv.node == 0 || !svc_mesh_can_dm(m->conv.node)) {
            continue;
        }
        bool seen = false;
        for (int k = 0; k < n; k++) {
            if (nodes[k] == m->conv.node) {
                seen = true;
                break;
            }
        }
        if (seen) {
            continue;
        }
        nodes[n] = m->conv.node;
        last_s[n] = m->time_s;
        n++;
    }
    for (int i = 0; i < mesh_nodedb_count() && n < cap; i++) {
        const mesh_node_t *peer = mesh_nodedb_at(i);
        if (!peer || !peer->has_chat || !svc_mesh_can_dm(peer->num)) {
            continue;
        }
        bool seen = false;
        for (int k = 0; k < n; k++) {
            if (nodes[k] == peer->num) {
                seen = true;
                break;
            }
        }
        if (seen) {
            continue;
        }
        nodes[n] = peer->num;
        last_s[n++] = 0;   /* no surviving message; do not invent a date */
    }
    return n;
}

/* From the direct thread: pick one of our pins and send it to this person. */
static void share_pick_cb(lv_event_t *e)
{
    const uint32_t id = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    os_modal_close();
    const svc_mesh_tx_t r = svc_mesh_waypoint_share(id, s_open.node);
    if (r != SVC_MESH_TX_OK) {
        const char *msg;
        if (r == SVC_MESH_TX_NO_SUCH) {
            msg = M(M_WP_ERR_GONE);
        } else if (r == SVC_MESH_TX_NO_CHAT) {
            msg = M(M_WP_ERR_NOCHAT);
        } else if (r == SVC_MESH_TX_UNMESSAGEABLE) {
            msg = M(M_DM_UNMESSAGEABLE);
        } else if (r == SVC_MESH_TX_NO_KEY) {
            msg = M(M_DM_WAITKEY);
        } else {
            msg = wp_tx_error(r);
        }
        tx_err_set(msg);
    } else {
        tx_err_set("");
    }
}

/* WHERE I AM, IN ONE TAP. A pin at our own fix, named for what it is, gone in
 * an hour, sent sealed to this person through the same path as a pin made in
 * the editor (svc_mesh_waypoint_send_to). Offered only with a fresh fix and a
 * clock that can date the expiry: without either there is nothing honest to
 * send, so the row is simply not there. Locked to us -- a location is not
 * something the other side edits. */
#define MY_LOCATION_S 3600u

static bool my_location_ready(int32_t *lat, int32_t *lon)
{
    return svc_mesh_own_position(lat, lon) && mesh_wp_clock_ok(now_s());
}

static void share_location_cb(lv_event_t *e)
{
    (void)e;
    os_modal_close();
    int32_t lat;
    int32_t lon;
    if (!s_open.dm || !my_location_ready(&lat, &lon)) {
        return;
    }
    mesh_wp_t w;
    memset(&w, 0, sizeof w);
    w.lat = lat;
    w.lon = lon;
    w.icon = 0x1F4CD;                                 /* the round pushpin */
    w.expire_s = now_s() + MY_LOCATION_S;
    w.locked_to = s_cfg.node_num ? s_cfg.node_num : 1u;
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        if (s_cfg.channels[i].enabled) {
            w.channel = (uint8_t)i;
            break;
        }
    }
    snprintf(w.name, sizeof w.name, "%s", M(M_MY_LOCATION));
    const svc_mesh_tx_t r = svc_mesh_waypoint_send_to(&w, s_open.node);
    if (r != SVC_MESH_TX_OK) {
        tx_err_set(wp_direct_error(r));
        return;
    }
    tx_err_set("");
    if (s_thread_root) {
        thread_sync();
        thread_to_bottom(LV_ANIM_ON);
    }
}

/* One row of the sheet: a pin, or our location at the top. */
static lv_obj_t *share_row(lv_obj_t *list, bool primary, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = lv_button_create(list);
    lv_obj_set_size(b, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(primary ? C_ACC : c_s2()), LV_PART_MAIN);
    lv_obj_set_style_radius(b, 24, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(b, 20, LV_PART_MAIN);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(b, 16, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    return b;
}

static void share_open_cb(lv_event_t *e)
{
    (void)e;
    if (!s_open.dm) {
        return;
    }
    char who[64];
    char t[200];
    node_label(s_open.node, who, sizeof who);
    lv_obj_t *card = os_modal_open(OS_MODAL_SHEET);
    lv_obj_set_style_pad_row(card, 16, 0);
    snprintf(t, sizeof t, M(M_WP_PICK_TITLE), who);
    lv_obj_t *h = text(card, t, &aether_font_32, C_T1);
    lv_label_set_long_mode(h, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(h, LV_PCT(100));

    int32_t lat;
    int32_t lon;
    const bool here = my_location_ready(&lat, &lon);
    if (here) {
        lv_obj_t *b = share_row(card, true, share_location_cb, NULL);
        lv_obj_t *g = glyph(b, AETHER_SYM_GPS, &aether_icons_28, 0xffffff);
        lv_obj_set_width(g, 48);
        lv_obj_set_style_text_align(g, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_obj_t *l = text(b, M(M_SEND_MY_LOCATION), &aether_font_26, 0xffffff);
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_width(l, 0);
        lv_obj_set_flex_grow(l, 1);
    }

    uint32_t ids[MESH_WPS_MAX];
    int n = 0;
    const uint32_t now = now_s();
    for (int i = 0; i < mesh_wps_count() && n < MESH_WPS_MAX; i++) {
        const mesh_wp_t *w = mesh_wps_at(i);
        if (w && mesh_wp_active(w, now)) {
            ids[n++] = w->id;
        }
    }
    if (n == 0 && !here) {
        modal_caption(card, M(M_WP_PICK_NONE));
        return;
    }

    if (n > 0) {
        lv_obj_t *list = lv_obj_create(card);
        lv_obj_remove_style_all(list);
        lv_obj_set_width(list, LV_PCT(100));
        lv_obj_set_height(list, LV_SIZE_CONTENT);
        lv_obj_set_style_max_height(list, lv_display_get_vertical_resolution(NULL) * 45 / 100, LV_PART_MAIN);
        lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(list, 8, LV_PART_MAIN);
        lv_obj_set_scroll_dir(list, LV_DIR_VER);
        for (int i = 0; i < n; i++) {
            const mesh_wp_t *w = mesh_wps_find(ids[i]);
            if (!w) {
                continue;
            }
            lv_obj_t *b = share_row(list, false, share_pick_cb, (void *)(uintptr_t)w->id);
            icon_slot(b, w->icon, 48, 34);
            lv_obj_t *nm = text(b, w->name, &aether_font_26, C_T1);
            lv_label_set_long_mode(nm, LV_LABEL_LONG_MODE_DOTS);
            lv_obj_set_width(nm, 0);
            lv_obj_set_flex_grow(nm, 1);
            char dist[24];
            if (wp_dist_text(w, dist, sizeof dist)) {
                text(b, dist, &aether_font_20, C_T2);
            }
        }
    }
    snprintf(t, sizeof t, M(M_WP_PICK_NOTE), who);
    modal_caption(card, t);
}

/* ---- the detail ---------------------------------------------------------- */

static void wp_detail_gone(lv_event_t *e)
{
    if (s_wp_detail_root == lv_event_get_target(e)) {
        s_wp_detail_root = s_wp_err = NULL;
    }
}

#include "meshtastic_geofence.inc"

static void wp_detail_create(lv_obj_t *root)
{
    s_wp_detail_root = root;
    lv_obj_remove_event_cb(root, wp_detail_gone);
    lv_obj_add_event_cb(root, wp_detail_gone, LV_EVENT_DELETE, NULL);
    lv_obj_t *body = frame(root, SEC_PINS, false);
    body_scrolls(body);
    lv_obj_set_style_pad_top(body, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(body, 32, LV_PART_MAIN);
    lv_obj_set_style_pad_row(body, 24, LV_PART_MAIN);
    s_wp_err = NULL;
    dyn_reset(VIEW_DETAIL);

    const mesh_wp_t *w = mesh_wps_find(s_wp);
    if (w == NULL) {
        empty(body, M(M_NOPINS), M(M_NOPINS_HINT));
        return;
    }
    svc_mesh_waypoint_seen(s_wp);       /* looking at it is what makes it seen */

    lv_obj_t *colA;
    lv_obj_t *colB;
    split_create(body, &colA, &colB);

    /* The heading: the pin's own glyph beside its name. */
    lv_obj_t *head = box(colA);
    lv_obj_set_size(head, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(head, 20, LV_PART_MAIN);
    lv_obj_t *slot = icon_slot(head, w->icon, 96, 56);
    lv_obj_set_style_radius(slot, 28, LV_PART_MAIN);
    lv_obj_set_style_bg_color(slot, lv_color_hex(C_ACC_DIM), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(slot, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_t *nm = text(head, w->name, &aether_font_32, C_T1);
    lv_label_set_long_mode(nm, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(nm, 0);
    lv_obj_set_flex_grow(nm, 1);
    if (w->desc[0]) {
        lv_obj_t *d = text(colA, w->desc, &aether_font_26, C_T2);
        lv_label_set_long_mode(d, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(d, LV_PCT(100));
    }

    const bool from_map = s_wp_map_origin && os_view_depth() == 2 && app_maps_has_return();
    if (from_map) {
        wide_button(colA, AETHER_SYM_MAPS, M(M_RETURN_MAP), false, wp_return_map_cb, NULL);
    } else {
        wide_button(colA, AETHER_SYM_MAPS, M(M_SHOW_MAP), false, wp_map_cb, NULL);
    }
    if (mesh_wp_has_area(w)) {
        wide_button(colA, NULL, G(G_ALERTS), true, gf_open_cb, NULL);
        wide_button(colA, NULL, G(G_SHARE), false, gf_share_cb, NULL);
    }
    if (mesh_wp_can_modify(w, s_cfg.node_num)) {
        wide_button(colA, NULL, M(M_WP_EDIT), true, wp_edit_cb, NULL);
    }
    lv_obj_t *del = wide_button(colA, AETHER_SYM_DELETE, M(M_WP_DELETE), false, wp_delete_cb, NULL);
    for (uint32_t i = 0; i < lv_obj_get_child_count(del); i++) {
        lv_obj_set_style_text_color(lv_obj_get_child(del, i), lv_color_hex(C_BAD), LV_PART_MAIN);
    }
    s_wp_err = text(colA, "", &aether_font_20, C_BAD);
    lv_obj_set_width(s_wp_err, LV_PCT(100));
    lv_label_set_long_mode(s_wp_err, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_hidden(s_wp_err, true);

    lv_obj_t *c = group_card(colB);
    char v[160];
    char who[64];
    char ch[48];
    char rel[80];
    snprintf(v, sizeof v, "%.5f, %.5f", w->lat / 1e7, w->lon / 1e7);
    kv_row(c, M(M_WP_POSITION), v, C_T1);
    int shape_id;
    if (w->has_box) {
        if (w->radius_m) {
            shape_id = G_COMBINED;
        } else {
            shape_id = G_BOX;
        }
    } else if (w->radius_m) {
        shape_id = G_CIRCLE;
    } else {
        shape_id = G_POINT;
    }
    kv_row(c, G(G_SHAPE), G(shape_id), C_T1);
    if (w->radius_m) {
        snprintf(v, sizeof v, "%u m", (unsigned)w->radius_m);
        kv_row(c, G(G_RADIUS), v, C_T1);
    }
    if (w->has_box) {
        snprintf(v, sizeof v, "%.5f, %.5f / %.5f, %.5f", w->box.south / 1e7, w->box.west / 1e7,
            w->box.north / 1e7, w->box.east / 1e7);
        kv_row(c, G(G_BOX), v, C_T1);
    }
    if (svc_mesh_fmt_relative(rel, sizeof rel, w->lat, w->lon)) {
        dyn_add(kv_row(c, M(M_WP_DISTANCE), rel, C_T1), w->id, DYN_REL, VIEW_DETAIL);
    }
    if (w->source_channel[0]) {
        snprintf(ch, sizeof ch, "%s", w->source_channel);
    } else {
        chan_name(w->channel, ch, sizeof ch);
    }
    const char *dest = ch;
    if (w->local_only) {
        dest = G(G_LOCAL_DEST);
    } else if (w->dm_node) {
        dest = node_label(w->dm_node, who, sizeof who);
    }
    kv_row(c, G(G_DESTINATION), dest, C_T1);
    kv_row(c, M(M_WP_BY), node_label(w->from, who, sizeof who), C_T1);
    if (w->from == 0 && w->tx != MESH_WP_TX_NONE && wp_state_text(w->tx)[0]) {
        kv_row(c, M(M_WP_STATUS), wp_state_text(w->tx), wp_state_colour(w->tx));
    }
    char exp[64];
    svc_mesh_fmt_expiry(exp, sizeof exp, w->expire_s, now_s());
    dyn_add(kv_row(c, M(M_WP_EXPIRES), exp, C_T1), w->id, DYN_EXPIRY, VIEW_DETAIL);
    if (w->locked_to == 0) {
        kv_row(c, M(M_WP_EDITING), M(M_WP_OPEN_TO_ALL), C_T1);
    } else if (w->locked_to == s_cfg.node_num) {
        kv_row(c, M(M_WP_EDITING), M(M_WP_ONLY_YOU), C_T1);
    } else {
        snprintf(v, sizeof v, M(M_WP_LOCKED_BY), node_label(w->locked_to, who, sizeof who));
        kv_row(c, M(M_WP_EDITING), v, C_T1);
    }
}

static void wp_open(uint32_t id)
{
    if (mesh_wps_find(id) == NULL) {
        return;
    }
    s_wp = id;
    s_wp_map_origin = false;
    const os_view_t v = {.on_create = wp_detail_create};
    os_view_push(&v);
}

/* ---- the Pins tab -------------------------------------------------------- */

EXT_RAM_BSS_ATTR static uint32_t s_pin_ids[MESH_WPS_MAX];
static int s_pin_n;
static int s_pin_filter;
static lv_obj_t *s_pin_btn;

static void pins_collect(void)
{
    s_pin_n = 0;
    const uint32_t now = now_s();
    for (int i = 0; i < mesh_wps_count() && s_pin_n < MESH_WPS_MAX; i++) {
        const mesh_wp_t *w = mesh_wps_at(i);
        if (w && mesh_wp_active(w, now) && (!s_pin_filter || mesh_wp_has_area(w) == (s_pin_filter == 2))) {
            s_pin_ids[s_pin_n++] = w->id;
        }
    }
}

static void pin_click_cb(lv_event_t *e)
{
    if (os_list_click_blocked(s_list, e)) {
        return;
    }
    wp_open((uint32_t)(uintptr_t)lv_event_get_user_data(e));
}

static void pin_row(lv_obj_t *parent, int index, void *user)
{
    (void)user;
    if (index < 0 || index >= s_pin_n) {
        return;
    }
    const mesh_wp_t *w = mesh_wps_find(s_pin_ids[index]);
    if (w == NULL) {
        return;
    }

    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_size(card, LV_PCT(100), 128);
    lv_obj_set_style_bg_opa(card, LV_OPA_TRANSP, LV_PART_MAIN);
    row_style(card);
    lv_obj_set_style_pad_ver(card, 0, LV_PART_MAIN);
    lv_obj_set_style_text_font(card, &aether_font_26, LV_PART_MAIN);
    lv_obj_add_event_cb(card, pin_click_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)w->id);
    if (index > 0) {
        lv_obj_t *h = box(card);
        lv_obj_set_floating(h, true);
        lv_obj_set_size(h, LV_PCT(100), 2);
        lv_obj_set_style_bg_color(h, lv_color_hex(c_ln()), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(h, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_align(h, LV_ALIGN_TOP_LEFT, AVATAR + 20, 0);
    }

    lv_obj_t *slot = icon_slot(card, w->icon, AVATAR, 42);
    lv_obj_set_style_radius(slot, 20, LV_PART_MAIN);
    lv_obj_set_style_bg_color(slot, lv_color_hex(C_ACC_DIM), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(slot, LV_OPA_COVER, LV_PART_MAIN);

    lv_obj_t *mid = lv_obj_create(card);
    lv_obj_remove_style_all(mid);
    lv_obj_set_width(mid, 0);
    lv_obj_set_flex_grow(mid, 1);
    lv_obj_set_height(mid, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(mid, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(mid, 2, LV_PART_MAIN);
    lv_obj_set_scrollable(mid, false);
    lv_obj_set_clickable(mid, false);
    char sub[160];
    char who[64];
    char ch[48];
    char age[40];
    lv_obj_t *nrow = lv_obj_create(mid);
    lv_obj_remove_style_all(nrow);
    lv_obj_set_size(nrow, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(nrow, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(nrow, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(nrow, 8, LV_PART_MAIN);
    lv_obj_set_scrollable(nrow, false);
    lv_obj_set_clickable(nrow, false);
    lv_obj_t *nl = lv_label_create(nrow);
    lv_label_set_text(nl, w->name);
    lv_label_set_long_mode(nl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_color(nl, lv_color_hex(C_T1), LV_PART_MAIN);
    lv_obj_set_flex_grow(nl, 0);
    lv_obj_set_style_max_width(nl, LV_PCT(80), LV_PART_MAIN);
    if (w->alerts & MESH_GF_ENABLED) {
        lv_obj_t *bell = lv_label_create(nrow);
        lv_label_set_text(bell, AETHER_SYM_BELL);
        lv_obj_set_style_text_font(bell, &aether_icons_20, 0);
    }
    if (w->locked_to) {
        lv_obj_t *lk = lv_label_create(nrow);
        lv_label_set_text(lk, AETHER_SYM_LOCK);
        lv_obj_set_style_text_font(lk, &aether_icons_20, LV_PART_MAIN);
        lv_obj_set_style_text_color(lk, lv_color_hex(C_T2), LV_PART_MAIN);
    }
    if (w->from == 0) {
        const char *st = wp_state_text(w->tx);
        snprintf(sub, sizeof sub, "%s%s%s%s%s", mesh_wp_has_area(w) ? G(w->has_box ? G_BOX : G_CIRCLE) : "",
            mesh_wp_has_area(w) ? " · " : "", w->local_only ? G(G_LOCAL_DEST) : M(M_YOU), st[0] ? " · " : "",
            st);
        lv_obj_t *s = line(mid, sub, wp_state_colour(w->tx));
        lv_obj_set_style_text_font(s, &aether_font_20, LV_PART_MAIN);
    } else {
        chan_name(w->channel, ch, sizeof ch);
        age[0] = '\0';
        if (w->changed_s && now_s() >= w->changed_s) {
            svc_mesh_fmt_age(age, sizeof age, now_s() - w->changed_s);
        }
        snprintf(sub, sizeof sub, "%s · %s%s%s", node_label(w->from, who, sizeof who), ch,
            age[0] ? " · " : "", age);
        lv_obj_t *s = line(mid, sub, C_T2);
        lv_obj_set_style_text_font(s, &aether_font_20, LV_PART_MAIN);
        dyn_add(s, w->id, DYN_SUB, VIEW_LIST);
    }

    lv_obj_t *right = lv_obj_create(card);
    lv_obj_remove_style_all(right);
    lv_obj_set_size(right, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(right, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_scrollable(right, false);
    lv_obj_set_clickable(right, false);
    char dist[24];
    if (wp_dist_text(w, dist, sizeof dist)) {
        lv_obj_t *d = lv_label_create(right);
        lv_label_set_text(d, dist);
        lv_obj_set_style_text_color(d, lv_color_hex(C_T1), LV_PART_MAIN);
        dyn_add(d, w->id, DYN_DIST, VIEW_LIST);
    }
    char exp[64];
    svc_mesh_fmt_expiry(exp, sizeof exp, w->expire_s, now_s());
    lv_obj_t *x = lv_label_create(right);
    lv_label_set_text(x, exp);
    lv_obj_set_style_text_font(x, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(x, lv_color_hex(C_T3), LV_PART_MAIN);
    dyn_add(x, w->id, DYN_EXPIRY, VIEW_LIST);
}

static void pin_here_cb(lv_event_t *e)
{
    (void)e;
    int32_t lat;
    int32_t lon;
    if (!svc_mesh_own_position(&lat, &lon)) {
        return;
    }
    wp_edit_open_new(lat, lon, false);
}

/* The button says why it cannot be pressed rather than sitting dead. */
static void pins_sync_btn(void)
{
    if (s_pin_btn == NULL) {
        return;
    }
    int32_t lat;
    int32_t lon;
    const bool fix = svc_mesh_own_position(&lat, &lon);
    lv_label_set_text(lv_obj_get_child(s_pin_btn, -1), fix ? M(M_PIN_HERE) : M(M_PIN_NOFIX));
    if (fix) {
        lv_obj_remove_state(s_pin_btn, LV_STATE_DISABLED);
    } else {
        lv_obj_add_state(s_pin_btn, LV_STATE_DISABLED);
    }
}

static void pin_filter_cb(lv_event_t *event)
{
    s_pin_filter = (int)lv_dropdown_get_selected(lv_event_get_target(event));
    if (s_main_root) {
        rebuild(s_main_root);
    }
}

static void pins_build(lv_obj_t *root)
{
    lv_obj_t *filter = zone_dropdown(root);
    char options[180];
    snprintf(options, sizeof options, "%s\n%s\n%s", G(G_FILTER_ALL), G(G_FILTER_POINTS), G(G_FILTER_ZONES));
    lv_dropdown_set_options(filter, options);
    lv_dropdown_set_selected(filter, s_pin_filter);
    lv_obj_set_size(filter, LV_PCT(100), OS_ROW_MIN);
    lv_obj_add_event_cb(filter, pin_filter_cb, LV_EVENT_VALUE_CHANGED, NULL);
    pins_collect();
    if (s_pin_n == 0) {
        empty(root, M(M_NOPINS), M(M_NOPINS_HINT));
    } else {
        s_list = os_list_create(root);
        os_list_set_virtual(s_list, 128);
        list_as_card(s_list, s_pin_n, 128);
        os_list_set(s_list, s_pin_n, pin_row, NULL);
        lv_obj_set_flex_grow(s_list, 1);
    }
    const int hidden = mesh_wps_count() - mesh_wps_active_count(now_s());
    if (hidden > 0) {
        char t[64];
        snprintf(t, sizeof t, M(M_PIN_EXPIRED), hidden);
        lv_obj_t *l = line(root, t, C_T3);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_obj_set_style_text_font(l, &aether_font_20, LV_PART_MAIN);
        lv_obj_set_style_pad_bottom(l, 12, LV_PART_MAIN);
    }
    /* Pushed to the bottom when the list is short, so it sits where a thumb is. */
    lv_obj_t *spacer = box(root);
    lv_obj_set_width(spacer, LV_PCT(100));
    lv_obj_set_flex_grow(spacer, s_pin_n == 0 ? 1 : 0);
    s_pin_btn = wide_button(root, AETHER_SYM_PIN, M(M_PIN_HERE), true, pin_here_cb, NULL);
    lv_obj_set_style_margin_bottom(s_pin_btn, 16, LV_PART_MAIN);
    pins_sync_btn();
}

/* Handed over by the map: a card's Detail button, and a long press. */
static void map_open_wp(uint32_t id)
{
    if (mesh_wps_find(id) == NULL) {
        return;
    }
    s_wp = id;
    os_app_open("meshtastic");
    if (strcmp(os_app_current(), "meshtastic") != 0) {
        return;
    }
    s_wp_map_origin = true;
    const os_view_t v = {.on_create = wp_detail_create, .on_back = wp_back};
    os_view_push(&v);
}

static void map_new_wp(double lat, double lon)
{
    os_app_open("meshtastic");
    if (strcmp(os_app_current(), "meshtastic") != 0) {
        return;
    }
    wp_edit_open_new(
        (int32_t)(lat * 1e7 + (lat < 0 ? -0.5 : 0.5)), (int32_t)(lon * 1e7 + (lon < 0 ? -0.5 : 0.5)), true);
}

/* ---------------------------------------------------------------- screen -- */

static void live_tick(lv_timer_t *t);
static lv_timer_t *s_live_timer;
static uint32_t s_seen_rev;
static uint32_t s_seen_nodes_rev;

static lv_obj_t *s_search_ta;

/* Retyping re-filters as you go: on a list of two hundred nodes, having to
 * confirm a search before seeing whether it matched anything is most of the
 * cost of using one. */
/* DEBOUNCED, BECAUSE A LETTER COSTS SIXTY ROWS.
 *
 * os_list_set() renders a page of 60, and a node row is a card and three
 * labels -- so re-filtering on every keystroke destroyed and rebuilt some two
 * hundred and forty LVGL objects between one letter and the next. Measured from
 * the outside as three seconds of a keyboard that had stopped responding.
 *
 * Nobody needs the list to settle between two letters of the same word. It
 * settles 300 ms after the typing stops, which reads as instant and does the
 * work once instead of once per character. */
static lv_timer_t *s_search_timer;

static void search_apply(lv_timer_t *t)
{
    lv_timer_delete(t);
    s_search_timer = NULL;
    rebuild_index();
    if (s_list) {
        list_as_card(s_list, s_idx_n, ROW_H);
        os_list_set(s_list, s_idx_n, node_row, NULL);
    }
}

static void search_cb(lv_event_t *e)
{
    lv_obj_t *ta = lv_event_get_target(e);
    const char *t = lv_textarea_get_text(ta);
    snprintf(s_search, sizeof s_search, "%s", t ? t : "");

    if (s_search_timer != NULL) {
        lv_timer_delete(s_search_timer);
    }
    s_search_timer = lv_timer_create(search_apply, 300, NULL);
}

static const char *sort_name(node_sort_t s)
{
    if (s == SORT_NAME) {
        return M(M_SORT_NAME);
    }
    if (s == SORT_HOPS) {
        return M(M_SORT_HOPS);
    }
    if (s == SORT_SIGNAL) {
        return M(M_SORT_SIGNAL);
    }
    return M(M_SORT_RECENT);
}

static void sort_pick_cb(lv_event_t *e)
{
    s_sort = (node_sort_t)(intptr_t)lv_event_get_user_data(e);
    os_modal_close();
    if (s_main_root) {
        rebuild(s_main_root);
    }
}

/* The four orders, in a sheet with the current one ticked: a row of chips
 * under the search would cost a row of the list for a choice made once in a
 * while. */
static void sort_cb(lv_event_t *e)
{
    (void)e;
    lv_obj_t *card = os_modal_open(OS_MODAL_SHEET);
    lv_obj_set_style_pad_hor(card, 24, 0);
    lv_obj_set_style_pad_row(card, 16, 0);
    text(card, M(M_SORT), &aether_font_32, C_T1);
    lv_obj_t *list = group_card(card);
    lv_obj_set_style_bg_color(list, lv_color_hex(c_s2()), LV_PART_MAIN);
    for (int i = 0; i < SORT_COUNT; i++) {
        if (i) {
            hairline(list, 20);
        }
        lv_obj_t *r = lv_obj_create(list);
        lv_obj_set_size(r, LV_PCT(100), OS_ROW_MIN);
        lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, LV_PART_MAIN);
        row_style(r);
        lv_obj_set_style_pad_ver(r, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(r, sort_pick_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *l =
            text(r, sort_name((node_sort_t)i), &aether_font_26, i == (int)s_sort ? C_ACC_TXT : C_T1);
        lv_obj_set_width(l, 0);
        lv_obj_set_flex_grow(l, 1);
        if (i == (int)s_sort) {
            glyph(r, AETHER_SYM_CHECK, &aether_icons_28, C_ACC_TXT);
        }
    }
}

static void favonly_cb(lv_event_t *e)
{
    (void)e;
    s_fav_only = !s_fav_only;
    if (s_main_root) {
        rebuild(s_main_root);
    }
}

/* A round tool button beside the search: a glyph, and on a wide screen its
 * word. Amber when the favourites filter is on, matching the star on a
 * favourite row and in the node detail -- one idea, one colour. */
static lv_obj_t *tool_button(
    lv_obj_t *bar, const char *sym, const char *label, bool on, uint32_t on_colour, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(bar);
    lv_obj_set_height(b, 88);
    lv_obj_set_style_min_width(b, 88, LV_PART_MAIN);
    lv_obj_set_width(b, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(on ? C_ACC_DIM : c_s1()), LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(c_s2()), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_style_pad_hor(b, label ? 24 : 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(b, 10, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    glyph(b, sym, &aether_icons_28, on ? on_colour : C_T2);
    if (label) {
        text(b, label, &aether_font_20, on ? C_T1 : C_T2);
    }
    return b;
}

#include "meshtastic_config.inc"

/* Whether the radio is listening, on what, and how many it has heard -- the
 * difference between an empty list and a broken one, said before anything. */
static void radio_line(lv_obj_t *body)
{
    lv_obj_t *r = box(body);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(r, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(r, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_top(r, screen_wide() ? 20 : 4, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(r, 4, LV_PART_MAIN);
    const bool on = svc_mesh_running();
    lv_obj_t *dot = box(r);
    lv_obj_set_size(dot, 12, 12);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(dot, lv_color_hex(on ? C_OK : C_T3), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, LV_PART_MAIN);
    char t[128];
    char nodes[32];
    int heard = 0;
    for (int i = 0; i < mesh_nodedb_count(); i++) {
        const mesh_node_t *n = mesh_nodedb_at(i);
        if (n && n->num != s_cfg.node_num) {
            heard++;
        }
    }
    snprintf(nodes, sizeof nodes, M(M_NODES_N), heard);
    const mesh_region_t *region = mesh_region_by_code(s_cfg.region);
    const char *region_name = region ? region->name : "";
    if (svc_mesh_discovery_active()) {
        snprintf(t, sizeof t, "%s · %s", J(J_TITLE), J(J_SCANNING));
    } else if (on) {
        snprintf(t, sizeof t, "%s · %s · %s", mesh_config_display_name(&s_cfg), region_name, nodes);
    } else {
        snprintf(t, sizeof t, "%s · %s · %s · %s", mesh_config_display_name(&s_cfg), region_name,
            M(M_RADIO_OFF), nodes);
    }
    lv_obj_t *l = text(r, t, &aether_font_20, C_T2);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(l, 0);
    lv_obj_set_flex_grow(l, 1);
}

static void nodes_build(lv_obj_t *body)
{
    rebuild_index();
    if (s_idx_n == 0 && s_search[0] == '\0' && !s_fav_only) {
        empty(body, M(M_NONODES), M(M_QUIET));
        return;
    }
    const bool wide = screen_wide();
    lv_obj_t *bar = box(body);
    lv_obj_set_size(bar, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_top(bar, wide ? 4 : 8, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(bar, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_column(bar, 16, LV_PART_MAIN);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    /* The search as a pill with its glyph inside it. */
    lv_obj_t *pill = box(bar);
    lv_obj_set_size(pill, 0, 88);
    lv_obj_set_flex_grow(pill, 1);
    lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(pill, lv_color_hex(c_s1()), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_pad_left(pill, 28, LV_PART_MAIN);
    lv_obj_set_style_pad_right(pill, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_column(pill, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(pill, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(pill, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    glyph(pill, AETHER_SYM_SEARCH, &aether_icons_28, C_T3);
    s_search_ta = lv_textarea_create(pill);
    lv_obj_set_width(s_search_ta, 0);
    lv_obj_set_flex_grow(s_search_ta, 1);
    lv_textarea_set_one_line(s_search_ta, true);
    lv_obj_set_scrollbar_mode(s_search_ta, LV_SCROLLBAR_MODE_OFF);   /* as the compose field */
    lv_obj_set_style_bg_opa(s_search_ta, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_search_ta, 0, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_search_ta, lv_color_hex(C_T3), LV_PART_TEXTAREA_PLACEHOLDER);
    lv_textarea_set_placeholder_text(s_search_ta, M(M_SEARCH));
    lv_textarea_set_max_length(s_search_ta, (uint32_t)sizeof s_search - 1);
    lv_textarea_set_text(s_search_ta, s_search);
    lv_obj_add_event_cb(s_search_ta, search_cb, LV_EVENT_VALUE_CHANGED, NULL);
    os_input_bind(s_search_ta);

    tool_button(bar, AETHER_SYM_STAR, wide ? M(M_FAV_ONLY) : NULL, s_fav_only, C_WARN, favonly_cb);
    tool_button(bar, AETHER_SYM_SORT, wide ? sort_name(s_sort) : NULL, false, C_T1, sort_cb);

    if (s_idx_n == 0) {
        /* Saying "nothing matched" while a filter is quietly on is how
         * somebody concludes the mesh is empty. */
        empty(body, M(M_NOMATCH), s_fav_only ? M(M_NOMATCH_FAV) : M(M_NOMATCH_HINT));
        return;
    }
    char cap[96];
    char n[32];
    snprintf(n, sizeof n, M(M_NODES_N), s_idx_n);
    snprintf(cap, sizeof cap, "%s · %s", n, sort_name(s_sort));
    lv_obj_t *cl = text(body, cap, &aether_font_20, C_T3);
    lv_obj_set_style_pad_left(cl, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(cl, 8, LV_PART_MAIN);

    s_list = os_list_create(body);
    os_list_set_virtual(s_list, ROW_H);
    list_as_card(s_list, s_idx_n, ROW_H);
    os_list_set(s_list, s_idx_n, node_row, NULL);
}

static void chats_build(lv_obj_t *body)
{
    collect_convs();
    config_channel_heading(body);
    if (s_conv_n == 0) {
        empty(body, M(M_NOMSG), M(M_QUIET));
        return;
    }
    s_list = os_list_create(body);
    lv_obj_set_style_pad_row(s_list, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(s_list, 24, LV_PART_MAIN);
    /* At most CONV_MAX (56) rows in two cards: the normal list holds them in
     * one page and lets each row follow its one- or two-line preview. */
    os_list_set(s_list, conv_item_count(), conv_item, NULL);
}

static void seg_cb(lv_event_t *e)
{
    const mesh_sec_t sec = (mesh_sec_t)(intptr_t)lv_event_get_user_data(e);
    lv_async_call(rail_go_async, (void *)(intptr_t)sec);
}

/* THE RAIL'S PROMISE: from anywhere, the top of a section. Every view above the
 * list goes -- the ones the map opened lose their way back first, so leaving
 * them is not a trip to the map -- and the section starts clean: no search,
 * scrolled to the top. Its filters stay, they are a preference. */
static void section_go(mesh_sec_t sec)
{
    if (s_main_root == NULL) {
        return;
    }
    s_map_origin = false;
    s_wp_map_origin = false;
    s_e_map_origin = false;
    os_modal_close();
    while (os_view_depth() > 1) {
        os_view_pop();
    }
    if (s_main_root == NULL) {
        return;
    }
    s_sec = sec;
    s_search[0] = '\0';
    rebuild(s_main_root);
}

static void rebuild(lv_obj_t *root)
{
    s_main_root = root;
    gnss_sync();
    /* Whatever this draw is about to show IS the current revision -- recorded
     * here so the watcher below does not immediately redraw it again. */
    s_seen_rev = mesh_msgs_revision();
    s_seen_nodes_rev = mesh_nodedb_revision();
    s_seen_wps_rev = mesh_wps_revision();
    s_pin_btn = NULL;
    s_search_ta = NULL;
    dyn_reset(VIEW_LIST);
    if (s_live_timer == NULL) {
        s_live_timer = lv_timer_create(live_tick, 700, NULL);
    }
    /* Re-read: a channel added in Settings while this app was open would
     * otherwise not exist as far as the list is concerned. */
    mesh_config_load(&s_cfg);
    os_swipe_close_open();
    s_list = NULL;
    lv_obj_clean(root);
    lv_obj_t *body = frame(root, s_sec, true);
    if (s_sec == SEC_OWN) {
        own_build(body);
        lv_obj_update_layout(root);
        return;
    }
    radio_line(body);

    if (s_sec == SEC_PINS) {
        pins_build(body);
    } else if (s_sec == SEC_NODES) {
        nodes_build(body);
    } else {
        chats_build(body);
    }
    /* Keyboard focus restoration needs the new rows' settled rectangles. */
    lv_obj_update_layout(root);
}

/* ============================================================ mesh beacons
 *
 * THE INVITATION, ONE BUTTON. A beacon's offered channel can be added only
 * when its mesh is on our radio -- every channel shares the primary's
 * frequency and modem -- and otherwise joining moves the whole radio. So the
 * sheet asks mesh_beacon_plan() which of the two it is and offers that one,
 * with the cost stated beside it; a switch asks once more, because it replaces
 * the channels and turns location sharing off. Reached from the beacon's
 * notification; nothing is applied without a press. */
static uint32_t s_beacon_id;
static lv_obj_t *s_beacon_err;
EXT_RAM_BSS_ATTR static mesh_config_t s_beacon_next;

static void beacon_sheet_open(uint32_t id);

static void beacon_say(const char *t)
{
    if (s_beacon_err == NULL) {
        return;
    }
    lv_label_set_text(s_beacon_err, t);
    lv_obj_set_hidden(s_beacon_err, false);
}

static void beacon_drop_note(void)
{
    char ref[16];
    snprintf(ref, sizeof ref, "b%08x", (unsigned)s_beacon_id);
    os_notify_drop_ref("meshtastic", ref);
}

static void beacon_apply(void)
{
    svc_mesh_beacon_t e;
    if (!svc_mesh_beacon_get(s_beacon_id, &e)) {
        beacon_say(M(M_BEACON_GONE));
        return;
    }
    mesh_config_load(&s_beacon_next);
    mesh_beacon_plan_t plan;
    mesh_beacon_plan(&e.beacon, &s_beacon_next, &plan);
    if (!mesh_beacon_join(&e.beacon, &plan, &s_beacon_next)) {
        beacon_say(plan.option == MESH_BEACON_ADD ? M(M_BEACON_FULL) : M(M_BEACON_FAILED));
        return;
    }
    if (!mesh_config_save(&s_beacon_next)) {
        beacon_say(M(M_BEACON_FAILED));
        return;
    }
    svc_mesh_reconfigure();
    beacon_drop_note();
    s_beacon_err = NULL;
    os_modal_close();
    if (s_main_root) {
        rebuild(s_main_root);
    }
}

static void beacon_add_cb(lv_event_t *e)
{
    (void)e;
    beacon_apply();
}
static void beacon_switch_do_cb(lv_event_t *e)
{
    (void)e;
    beacon_apply();
}
static void beacon_back_cb(lv_event_t *e)
{
    (void)e;
    beacon_sheet_open(s_beacon_id);
}

static void beacon_ignore_cb(lv_event_t *e)
{
    (void)e;
    beacon_drop_note();
    s_beacon_err = NULL;
    os_modal_close();
}

static lv_obj_t *beacon_wrap(lv_obj_t *parent, const char *t, const lv_font_t *font, uint32_t col)
{
    lv_obj_t *l = text(parent, t, font, col);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(l, LV_PCT(100));
    return l;
}

static void beacon_error_line(lv_obj_t *card)
{
    s_beacon_err = beacon_wrap(card, "", &aether_font_20, C_BAD);
    lv_obj_set_hidden(s_beacon_err, true);
}

static void beacon_switch_cb(lv_event_t *e)
{
    (void)e;
    svc_mesh_beacon_t b;
    if (!svc_mesh_beacon_get(s_beacon_id, &b)) {
        beacon_say(M(M_BEACON_GONE));
        return;
    }
    mesh_config_load(&s_beacon_next);
    mesh_beacon_plan_t plan;
    mesh_beacon_plan(&b.beacon, &s_beacon_next, &plan);
    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
    lv_obj_set_style_pad_row(card, 16, 0);
    text(card, M(M_BEACON_SWITCH_Q), &aether_font_32, C_T1);
    char note[320];
    snprintf(note, sizeof note, M(M_BEACON_SWITCH_NOTE), plan.our_modem ? plan.our_modem : "—");
    beacon_wrap(card, note, &aether_font_26, C_T1);
    big_button(card, M(M_BEACON_SWITCH_DO), 0x1f6feb, 0xffffff, beacon_switch_do_cb, NULL);
    big_button(card, M(M_WP_CANCEL), 0x30363d, 0xe6edf3, beacon_back_cb, NULL);
    beacon_error_line(card);
}

static void beacon_freq_text(char *out, size_t cap, uint32_t hz)
{
    if (hz == 0) {
        snprintf(out, cap, "—");
    } else {
        snprintf(out, cap, "%.3f MHz", hz / 1e6);
    }
}

static void beacon_sheet_open(uint32_t id)
{
    s_beacon_id = id;
    s_beacon_err = NULL;
    svc_mesh_beacon_t e;
    lv_obj_t *card = os_modal_open(OS_MODAL_SHEET);
    lv_obj_set_style_pad_hor(card, 24, 0);
    lv_obj_set_style_pad_row(card, 14, 0);
    if (!svc_mesh_beacon_get(id, &e)) {
        beacon_wrap(card, M(M_BEACON_GONE), &aether_font_26, C_T2);
        big_button(card, M(M_BEACON_IGNORE), 0x30363d, 0xe6edf3, beacon_ignore_cb, NULL);
        return;
    }
    mesh_config_load(&s_beacon_next);
    mesh_beacon_plan_t plan;
    mesh_beacon_plan(&e.beacon, &s_beacon_next, &plan);

    /* Who invites, and to what. */
    lv_obj_t *head = box(card);
    lv_obj_set_size(head, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(head, 14, LV_PART_MAIN);
    glyph(head, SYM_BEACON, &aether_icons_28, C_ACC);
    lv_obj_t *t = text(head,
        e.beacon.has_channel && e.beacon.channel.name[0] ? e.beacon.channel.name : M(M_BEACON_TITLE),
        &aether_font_32, C_T1);
    lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(t, 0);
    lv_obj_set_flex_grow(t, 1);
    char who[48];
    char seen[16];
    char heard[48];
    char from[128];
    ago(seen, sizeof seen, e.heard_s, now_s());
    if (e.rssi) {
        snprintf(heard, sizeof heard, "%d dBm · %s", e.rssi, seen);
    } else {
        snprintf(heard, sizeof heard, "%s", seen);
    }
    snprintf(from, sizeof from, M(M_BEACON_FROM), node_label(e.from, who, sizeof who), heard);
    text(card, from, &aether_font_20, C_T2);
    if (e.beacon.message[0]) {
        beacon_wrap(card, e.beacon.message, &aether_font_26, C_T1);
    }

    /* What it offers, beside what we have: the radio decides the button. */
    if (e.beacon.has_channel) {
        lv_obj_t *c = group_card(card);
        lv_obj_set_style_bg_color(c, lv_color_hex(c_s2()), LV_PART_MAIN);
        const bool same_modem = plan.modem && plan.our_modem && !strcmp(plan.modem, plan.our_modem);
        char v[96];
        char yours[64];
        snprintf(yours, sizeof yours, M(M_BEACON_YOURS), plan.our_modem ? plan.our_modem : "—");
        snprintf(
            v, sizeof v, "%s · %s", plan.modem ? plan.modem : "—", same_modem ? M(M_BEACON_SAME) : yours);
        kv_row(c, M(M_BEACON_RADIO), v, same_modem ? C_T1 : C_WARN);
        char f[24];
        char of[24];
        beacon_freq_text(f, sizeof f, plan.freq_hz);
        beacon_freq_text(of, sizeof of, plan.our_freq_hz);
        const bool same_freq = plan.freq_hz && plan.freq_hz == plan.our_freq_hz;
        snprintf(yours, sizeof yours, M(M_BEACON_YOURS), of);
        snprintf(v, sizeof v, "%s · %s", f, same_freq ? M(M_BEACON_SAME) : yours);
        kv_row(c, M(M_BEACON_FREQ), v, same_freq ? C_T1 : C_WARN);
        const mesh_region_t *r = mesh_region_by_code(plan.region);
        kv_row(c, M(M_BEACON_REGION), r ? r->name : "—", C_T1);
        const sec_look_t sec = psk_security(&e.beacon.channel);
        kv_row(c, M(M_SECURITY), M(sec.label), sec.fg);
    }

    char note[320];
    switch (plan.option) {
    case MESH_BEACON_ADD:
        snprintf(note, sizeof note, "%s", M(M_BEACON_ADD_NOTE));
        break;
    case MESH_BEACON_JOINED:
        snprintf(note, sizeof note, "%s", M(M_BEACON_JOINED));
        break;
    case MESH_BEACON_UNSUPPORTED:
        snprintf(note, sizeof note, "%s", M(M_BEACON_UNSUPPORTED));
        break;
    case MESH_BEACON_SWITCH:
        snprintf(note, sizeof note, M(M_BEACON_SWITCH_NOTE), plan.our_modem ? plan.our_modem : "—");
        break;
    default:
        snprintf(note, sizeof note, "%s", M(M_BEACON_TEXT));
        break;
    }
    beacon_wrap(card, note, &aether_font_20, C_T2);

    if (plan.option == MESH_BEACON_ADD) {
        big_button(card, M(M_BEACON_ADD), 0x1f6feb, 0xffffff, beacon_add_cb, NULL);
    } else if (plan.option == MESH_BEACON_SWITCH) {
        big_button(card, M(M_BEACON_SWITCH), 0x1f6feb, 0xffffff, beacon_switch_cb, NULL);
    }
    big_button(card, M(M_BEACON_IGNORE), 0x30363d, 0xe6edf3, beacon_ignore_cb, NULL);
    beacon_error_line(card);
}

/* A notification reference's id: eight hex digits, non-zero. */
static bool ref_hex_id(const char *hex, uint32_t *id)
{
    char *end;
    const unsigned long v = strtoul(hex, &end, 16);
    if (*end != '\0' || v == 0 || v > UINT32_MAX) {
        return false;
    }
    *id = (uint32_t)v;
    return true;
}

/* A conversation reference: "d" and a node, or "c" and a channel slot. */
static bool ref_conv(const char *ref, mesh_conv_t *target)
{
    if (ref[0] == 'd' && strlen(ref) == 9) {
        uint32_t node = 0;
        if (!ref_hex_id(ref + 1, &node)) {
            return false;
        }
        target->dm = true;
        target->node = node;
        return true;
    }
    if (ref[0] == 'c') {
        char *end;
        unsigned long channel = strtoul(ref + 1, &end, 10);
        if (end != ref + 1 && *end == '\0' && channel < MESH_CHANNEL_SLOTS) {
            target->channel = (uint8_t)channel;
            return true;
        }
    }
    return false;
}

/* Where a notification points. */
typedef struct {
    mesh_conv_t target;
    bool thread;
    uint32_t wp;
    uint32_t beacon;
} open_ref_t;

/* Reads a notification's reference: a beacon ("b"), a page ("p"), a
 * waypoint or zone event ("w", "g"), an alert ("a") or a conversation. */
static void ref_parse(const char *ref, open_ref_t *o)
{
    if (ref[0] == 'b' && strlen(ref) == 9) {
        /* A mesh beacon's invitation, over whatever section was showing. */
        ref_hex_id(ref + 1, &o->beacon);
    } else if (ref[0] == 'p' && strlen(ref) == 20) {
        unsigned peer = 0;
        unsigned id = 0;
        char direction = 0;
        if (sscanf(ref, "p%8x:%8x:%c", &peer, &id, &direction) == 3 && peer &&
            (direction == 'i' || direction == 'o') && mesh_msgs_page_find(peer, id, direction == 'o')) {
            o->target.dm = true;
            o->target.node = peer;
            o->thread = true;
        }
    } else if (ref[0] == 'w' || ref[0] == 'g') {
        /* A waypoint notification: its detail, or the Pins tab for the summary. */
        s_sec = SEC_PINS;
        if (strlen(ref) == 9) {
            ref_hex_id(ref + 1, &o->wp);
        }
    } else if (ref[0] != '\0') {
        /* An alert's notice ("a" and a conversation) opens the conversation
         * it came from, like a message's. */
        if (ref[0] == 'a' && ref[1] != '\0') {
            ref++;
        }
        s_sec = SEC_CHATS;
        o->thread = ref_conv(ref, &o->target);
    }
}

static void on_create(lv_obj_t *root)
{
    s_map_origin = false;
    s_wp_map_origin = false;
    s_sec = SEC_CHATS;
    mesh_config_load(&s_cfg);
    mesh_config_ensure_identity(&s_cfg);
    svc_mesh_waypoints_load();
    /* When the radio has run, svc_mesh already restored these stores. When it
     * has never run (radio disabled), the app still needs the card history.
     * Never reload a populated live store: the card can lag reception by a
     * minute and a reload would erase the very message that notified us. */
    svc_mesh_history_load();

    /* Opened from a notification? Then go where it points rather than to the
     * list — the reference is consumed, so opening the app by hand afterwards
     * lands here as usual. */
    const char *ref = os_notify_take_ref("meshtastic");
    open_ref_t o = {0};
    const bool open_zone_event = ref && ref[0] == 'g';
    if (ref != NULL) {
        ref_parse(ref, &o);
    }

    if (s_pending_open_set) {
        /* Opened from an alert's ringing screen. */
        s_pending_open_set = false;
        o.target = s_pending_open;
        o.thread = true;
        s_sec = SEC_CHATS;
    }
    rebuild(root);
    if (o.wp) {
        wp_open(o.wp);
        if (open_zone_event) {
            gf_event_latest();
        }
    }
    if (o.beacon) {
        beacon_sheet_open(o.beacon);
    }
    if (o.thread) {
        s_open = o.target;
        const os_view_t v = {.on_create = thread_create};
        os_view_push(&v);
    }
}

/* THE LIST REDRAWS ITSELF WHEN THE MESH MOVES.
 *
 * Standing on the conversation list while a message arrives shows the new
 * unread counts and delivery marks without leaving the app.
 *
 * Gated on the store's revision rather than done every tick. Rebuilding this
 * list unconditionally at 1 Hz would throw away the scroll position and redo
 * the whole index for nothing, which would make the node search unusable. */
static void live_tick(lv_timer_t *t)
{
    (void)t;
    if (s_main_root == NULL) {
        return;
    }
    gnss_sync();
    pins_sync_btn();                 /* a fix arriving enables the button */
    {
        /* Expiries, ages and distances tick on their own; a pin that lapsed has
         * to leave the view it is in. */
        const unsigned lapsed = dyn_tick();
        if ((lapsed & (1u << VIEW_THREAD)) && s_thread_root) {
            thread_sync();
        }
        if ((lapsed & (1u << VIEW_DETAIL)) && s_wp_detail_root) {
            lv_obj_clean(s_wp_detail_root);
            wp_detail_create(s_wp_detail_root);
        }
        if ((lapsed & (1u << VIEW_LIST)) && s_sec == SEC_PINS && s_thread_root == NULL &&
            os_view_depth() == 1) {
            rebuild(s_main_root);
            return;
        }
    }
    {
        const uint32_t wrev = mesh_wps_revision();
        if (wrev != s_seen_wps_rev) {
            s_seen_wps_rev = wrev;
            if (s_wp_detail_root) {
                /* The body is what scrolls: child 1, after the rail. */
                lv_obj_t *bd = lv_obj_get_child(s_wp_detail_root, 1);
                const int32_t y = bd ? lv_obj_get_scroll_y(bd) : 0;
                lv_obj_clean(s_wp_detail_root);
                wp_detail_create(s_wp_detail_root);
                lv_obj_update_layout(s_wp_detail_root);
                bd = lv_obj_get_child(s_wp_detail_root, 1);
                if (bd) {
                    lv_obj_scroll_to_y(bd, y, LV_ANIM_OFF);
                }
                return;
            }
            /* Nothing pushed over the list: it is on screen and stale. */
            if (s_sec == SEC_PINS && s_thread_root == NULL && os_view_depth() == 1) {
                rebuild(s_main_root);
                return;
            }
        }
    }
    /* A thread on top owns the screen; the list underneath is redrawn by
     * on_resume() when it comes back. Rebuilding it here would be work nobody
     * can see, once per message. */
    if (s_thread_root != NULL) {
        return;
    }
    const uint32_t rev = mesh_msgs_revision();
    const uint32_t nodes_rev = mesh_nodedb_revision();
    if (rev == s_seen_rev && nodes_rev == s_seen_nodes_rev) {
        return;
    }
    s_seen_rev = rev;
    s_seen_nodes_rev = nodes_rev;
    if (s_detail_root) {
        detail_refresh_async(NULL);
        return;
    }
    if (s_sec == SEC_NODES && s_list != NULL && os_view_depth() == 1) {
        rebuild_index();
        list_as_card(s_list, s_idx_n, ROW_H);
        os_list_update(s_list, s_idx_n, node_row, NULL);
        return;
    }
    /* Adaptive cards need the scroll offset restored before keyboard focus
     * looks for the rebuilt control at the old on-screen position. */
    const int32_t y = s_list ? lv_obj_get_scroll_y(s_list) : 0;
    rebuild(s_main_root);
    if (s_list) {
        lv_obj_scroll_to_y(s_list, y, LV_ANIM_OFF);
    }
}

static void on_resume(void)
{
    if (s_main_root != NULL) {
        rebuild(s_main_root);
    }
}

static void on_destroy(void)
{
    os_swipe_close_open();
    /* A section tapped just before leaving must not land on the next opening. */
    for (int sec = 0; sec < SEC_COUNT; sec++) {
        lv_async_call_cancel(rail_go_async, (void *)(intptr_t)sec);
    }
    lv_async_call_cancel(detail_refresh_async, NULL);
    /* Every pointer this file keeps into the tree, dropped together. A stale
     * one is how a screen ends up drawn into another screen. */
    s_list = NULL;
    if (s_search_timer) {
        lv_timer_delete(s_search_timer);
        s_search_timer = NULL;
    }
    if (s_live_timer) {
        lv_timer_delete(s_live_timer);
        s_live_timer = NULL;
    }
    for (trace_card_t *ctx = s_trace_cards; ctx; ctx = ctx->next) {
        trace_card_stop(ctx);
    }
    s_main_root = s_detail_root = s_detail_body = NULL;
    s_wp_detail_root = s_wp_err = s_pin_btn = NULL;
    gnss_sync();
    s_send_btn = NULL;
    s_compose_block = 0;
    s_thread_root = s_compose_bar = s_compose = s_tx_err = s_share_btn = NULL;
    s_search_ta = NULL;
}

static const char *app_name(void)
{
    return M(M_APP);
}

static const os_app_t APP = {
    .id = "meshtastic",
    .name = app_name,
    .icon = AETHER_SYM_MESH,
    .color = 0x7048e8,
    .needs_sd = true,          /* messages and the node list live on the card */
    .on_create = on_create,
    .on_destroy = on_destroy,
    /* WITHOUT THIS THE UNREAD BADGE NEVER CLEARED. os_core.h warns about
     * exactly this case in as many words: os_view_pop() reveals the root as it
     * was left rather than rebuilding it, so a list whose rows a detail view
     * can change shows stale ones. Reading a conversation marks it read and the
     * badge beside it kept its old number until the app was closed. */
    .on_resume = on_resume,
    .notifies = true,
};

/* --- a critical alert, ringing ------------------------------------------------
 *
 * svc_mesh files the message and hands it here, on the radio task, at most once
 * a minute per sender. It rings the way the alarm does -- os_ring: the full
 * screen in front of the lock, the tone through Silent, the buzz, the screen
 * held on -- and a muted conversation rings too: it is an alert. Sixty seconds,
 * then it stops by itself and stays behind as a notice until it is read.
 * Silence stops the sound and keeps the notice; Open goes to the conversation.
 * The clock alarm outranks it (os_ring's order). */
#define ALERT_RING_S 60

#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
static portMUX_TYPE s_ring_lock = portMUX_INITIALIZER_UNLOCKED;
#define RING_LOCK()   portENTER_CRITICAL(&s_ring_lock)
#define RING_UNLOCK() portEXIT_CRITICAL(&s_ring_lock)
#else
#include <pthread.h>
static pthread_mutex_t s_ring_lock = PTHREAD_MUTEX_INITIALIZER;
#define RING_LOCK()   pthread_mutex_lock(&s_ring_lock)
#define RING_UNLOCK() pthread_mutex_unlock(&s_ring_lock)
#endif
static svc_mesh_alert_t s_ring_alert;
static int64_t s_ring_at_us;
static bool s_ring_expiring;

static void ring_snapshot(svc_mesh_alert_t *out, int64_t *at)
{
    RING_LOCK();
    *out = s_ring_alert;
    if (at) {
        *at = s_ring_at_us;
    }
    RING_UNLOCK();
}

static void ring_expire_async(void *p)
{
    (void)p;
    s_ring_expiring = false;
    os_ring_clear(OS_RING_MESH);
}

static const char *ring_title(void)
{
    static char who[64];
    svc_mesh_alert_t a;
    ring_snapshot(&a, NULL);
    node_label(a.from, who, sizeof who);
    return who;
}

static void ring_text(char *big, size_t big_n, char *sub, size_t sub_n)
{
    svc_mesh_alert_t a;
    int64_t at;
    ring_snapshot(&a, &at);
    snprintf(big, big_n, "%s", M(M_ALERT));         /* ASCII in every language */
    snprintf(sub, sub_n, "%s", a.text);
    /* Asked every 200 ms: the clock that ends the ring lives here. */
    if (!s_ring_expiring && esp_timer_get_time() - at >= (int64_t)ALERT_RING_S * 1000000) {
        s_ring_expiring = true;
        lv_async_call(ring_expire_async, NULL);
    }
}

static void ring_detail(char *buf, size_t n)
{
    svc_mesh_alert_t a;
    ring_snapshot(&a, NULL);
    char where[64];
    char hops[32];
    char when[16];
    conv_title(&a.conv, where, sizeof where);
    hops_text(hops, sizeof hops, a.hops);
    clock_text(when, sizeof when, a.time_s);
    if (a.conv.dm) {
        snprintf(buf, n, "%s · %s", hops, when);
    } else {
        snprintf(buf, n, "#%s · %s · %s", where, hops, when);
    }
}

static void ring_chip(char *buf, size_t n)
{
    snprintf(buf, n, M(M_ALERT_FROM), ring_title());
}

static const char *ring_silence_label(void)
{
    return M(M_ALERT_SILENCE);
}
static const char *ring_open_label(void)
{
    return M(M_ALERT_OPEN);
}

/* Opening: into the app if it is not in front, then to that conversation. */

static void alert_open_async(void *p)
{
    (void)p;
    svc_mesh_alert_t a;
    ring_snapshot(&a, NULL);
    if (strcmp(os_app_current(), "meshtastic") != 0 || s_main_root == NULL) {
        s_pending_open = a.conv;
        s_pending_open_set = true;
        os_app_open("meshtastic");
        return;
    }
    s_map_origin = s_wp_map_origin = s_e_map_origin = false;
    os_modal_close();
    while (os_view_depth() > 1) {
        os_view_pop();
    }
    s_sec = SEC_CHATS;
    rebuild(s_main_root);
    s_open = a.conv;
    const os_view_t v = {.on_create = thread_create};
    os_view_push(&v);
}

static void ring_silence(void)
{
    os_ring_clear(OS_RING_MESH);
}
static void ring_open(void)
{
    os_ring_clear(OS_RING_MESH);
    lv_async_call(alert_open_async, NULL);
}

/* The notice it leaves: its own reference, "a" + the conversation's, so the
 * conversation's ordinary notice and this one do not replace each other, and
 * reading the conversation drops both (thread_mark_read). */
static void ring_notify(void)
{
    svc_mesh_alert_t a;
    ring_snapshot(&a, NULL);
    char ref[24];
    char cref[20];
    char title[OS_NOTE_TITLE_LEN];
    conv_ref(&a.conv, cref, sizeof cref);
    snprintf(ref, sizeof ref, "a%s", cref);
    snprintf(title, sizeof title, M(M_ALERT_FROM), ring_title());
    os_notify_post_ref_quiet("meshtastic", OS_NOTE_ALERT, title, a.text, ref);
}

static const os_ring_desc_t ALERT_RING = {
    .icon = AETHER_SYM_WARNING,
    .color = C_BAD,
    .title = ring_title,
    .text = ring_text,
    .detail = ring_detail,
    .chip = ring_chip,
    .label = {ring_silence_label, ring_open_label},
    .action = {ring_silence, ring_open},
    .notify = ring_notify,
};

/* On the radio task: os_ring_raise() is safe from any task. */
static void on_mesh_alert(const svc_mesh_alert_t *a)
{
    RING_LOCK();
    s_ring_alert = *a;
    s_ring_at_us = esp_timer_get_time();
    RING_UNLOCK();
    s_ring_expiring = false;
    os_ring_raise(OS_RING_MESH, &ALERT_RING, true);
}

/* Handed a node number by the map's card. The map knows where the dot is; only
 * this app knows the rest, and this is the way in without Home > Meshtastic >
 * Nodes > find the row again for a node already under the thumb. */
static void map_open_node(uint32_t num)
{
    const mesh_node_t *n = mesh_nodedb_find(num);
    if (n == NULL) {
        return;
    }
    s_node_whois_asked = svc_mesh_request_recent_nodeinfo(num);
    s_node = num;

    os_app_open("meshtastic");
    /* It can refuse -- the app is gated on the microSD -- and pushing the
     * detail anyway would stack it on whatever app is still in front. */
    if (strcmp(os_app_current(), "meshtastic") != 0) {
        return;
    }
    s_map_origin = true;
    const os_view_t v = {.on_create = node_detail_create, .on_back = node_back};
    os_view_push(&v);
}

#ifdef AETHER_SIM
void app_meshtastic_sim_editor_name(const char *name)
{
    if (s_e_name) {
        lv_textarea_set_text(s_e_name, name);
    }
}
void app_meshtastic_sim_editor_dest(void)
{
    if (s_e_root) {
        e_chan_cb(NULL);
    }
}
#endif

#include "meshtastic_paging.inc"

void app_meshtastic_register(void)
{
    os_app_register(&APP);
    os_ring_init();
    svc_mesh_set_alert_handler(on_mesh_alert);
    lv_timer_create(page_ui_tick, 200, NULL);
    app_maps_set_mesh_handler(map_open_node);
    app_maps_set_waypoint_handler(map_open_wp, map_new_wp);
}
