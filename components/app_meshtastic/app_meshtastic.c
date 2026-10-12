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
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "aether_font.h"
#include "aether_icons.h"
#include "mesh_config.h"
#include "mesh_hw_model.h"
#include "mesh_msgs.h"
#include "app_maps.h"
#include "mesh_nodedb.h"
#include "mesh_position.h"
#include "mesh_waypoints.h"
#include "emoji.h"
#include "aether_emoji.h"
#include "svc_gnss.h"
#include "os_core.h"
#include "os_i18n.h"
#include "os_list.h"
#include "os_notify.h"
#include "os_power.h"
#include <time.h>

#include "os_input.h"
#include "os_modal.h"
#include "svc_mesh.h"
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

/* The wall clock, in seconds. os_time has no "now" of its own -- it formats
 * timestamps rather than producing them -- so this is time(), which os_time_init
 * has already pointed at the RTC. Zero until something has synced, and every
 * caller here treats zero as "do not judge age". */
static uint32_t now_s(void) { return (uint32_t)time(NULL); }

EXT_RAM_BSS_ATTR static mesh_config_t s_cfg;
static lv_obj_t     *s_list;
static int           s_tab;      /* 0 all, 1 channels, 2 directs */
static bool          s_nodes;    /* the nodes tab rather than conversations */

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
    if (u[0] < 0x80) return u[0];
    if ((u[0] & 0xE0) == 0xC0) return ((u[0] & 0x1Fu) << 6) | (u[1] & 0x3Fu);
    if ((u[0] & 0xF0) == 0xE0) return ((u[0] & 0x0Fu) << 12) | ((u[1] & 0x3Fu) << 6) | (u[2] & 0x3Fu);
    return ((u[0] & 0x07u) << 18) | ((u[1] & 0x3Fu) << 12) | ((u[2] & 0x3Fu) << 6) | (u[3] & 0x3Fu);
}

/* Who, by node number: "You" for ourselves, the name when we have one, the
 * !id when we do not. */
static const char *node_label(uint32_t num, char *buf, size_t cap)
{
    if (num == 0) { snprintf(buf, cap, "%s", M(M_YOU)); return buf; }
    const mesh_node_t *n = mesh_nodedb_find(num);
    char nm[48];
    if (n && (n->long_name[0] || n->short_name[0])) snprintf(buf, cap, "%s", mesh_nodedb_name(n, nm, sizeof nm));
    else snprintf(buf, cap, "!%08x", (unsigned)num);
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
    case MESH_WP_TX_QUEUED:   return M(M_WP_ST_QUEUED);
    case MESH_WP_TX_SENT:     return M(M_WP_ST_SENT);
    /* A neighbour repeating it is tracked (and tested) but is not a status the
     * screens announce: it reads as sent, which it is. */
    case MESH_WP_TX_REPEATED: return M(M_WP_ST_SENT);
    case MESH_WP_TX_FAILED:   return M(M_WP_ST_FAILED);
    default:                  return "";
    }
}

static uint32_t wp_state_colour(mesh_wp_tx_t st)
{
    switch (st) {
    case MESH_WP_TX_REPEATED: return 0x3fb950;
    case MESH_WP_TX_FAILED:   return 0xf0b429;
    default:                  return 0x8a949e;
    }
}

/* Distance alone, for a list column; the bearing is the detail's business. */
static bool wp_dist_text(const mesh_wp_t *w, char *out, size_t cap)
{
    int32_t lat, lon;
    if (!svc_mesh_own_position(&lat, &lon)) { if (cap) out[0] = '\0'; return false; }
    svc_mesh_fmt_distance(out, cap, mesh_position_distance_m(lat, lon, w->lat, w->lon));
    return true;
}

static const char *wp_tx_error(svc_mesh_tx_t r)
{
    switch (r) {
    case SVC_MESH_TX_NO_RADIO:    return M(M_TX_NORADIO);
    case SVC_MESH_TX_DUTY_SPENT:  return M(M_TX_DUTY);
    case SVC_MESH_TX_NO_CHANNEL:  return M(M_TX_NOCHANNEL);
    case SVC_MESH_TX_NOT_ALLOWED: return M(M_WP_ERR_LOCKED);
    case SVC_MESH_TX_NO_POSITION: return M(M_WP_ERR_NOPOS);
    case SVC_MESH_TX_TOO_LONG:    return M(M_WP_ERR_NAME);
    default:                      return M(M_TX_BUSY);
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
typedef enum { DYN_EXPIRY, DYN_DIST, DYN_REL, DYN_META, DYN_SUB } dyn_kind_t;
enum { VIEW_LIST = 0, VIEW_THREAD = 1, VIEW_DETAIL = 2 };
#define DYN_MAX 160
static struct { lv_obj_t *label; uint32_t id; uint8_t kind, view; } s_dyn[DYN_MAX];
static int s_dyn_n;

static void dyn_gone_cb(lv_event_t *e)
{
    lv_obj_t *t = lv_event_get_target(e);
    for (int i = 0; i < s_dyn_n; i++) if (s_dyn[i].label == t) s_dyn[i].label = NULL;
}

static void dyn_compact(void)
{
    int k = 0;
    for (int i = 0; i < s_dyn_n; i++) if (s_dyn[i].label) s_dyn[k++] = s_dyn[i];
    s_dyn_n = k;
}

/* A view is being rebuilt: forget what it had registered. */
static void dyn_reset(int view)
{
    for (int i = 0; i < s_dyn_n; i++) if (s_dyn[i].view == view) s_dyn[i].label = NULL;
    dyn_compact();
}

static void dyn_add(lv_obj_t *label, uint32_t id, dyn_kind_t kind, int view)
{
    if (!label) return;
    if (s_dyn_n >= DYN_MAX) dyn_compact();
    if (s_dyn_n >= DYN_MAX) return;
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
    char a[80], b[80], who[64], ch[48], age[40];
    switch (kind) {
    case DYN_EXPIRY:
        svc_mesh_fmt_expiry(out, cap, w->expire_s, now);
        break;
    case DYN_DIST:
        if (!wp_dist_text(w, out, cap) && cap) out[0] = '\0';
        break;
    case DYN_REL:
        if (!svc_mesh_fmt_relative(out, cap, w->lat, w->lon) && cap) out[0] = '\0';
        break;
    case DYN_META:
        svc_mesh_fmt_expiry(b, sizeof b, w->expire_s, now);
        if (svc_mesh_fmt_relative(a, sizeof a, w->lat, w->lon)) snprintf(out, cap, "%s \xC2\xB7 %s", a, b);
        else snprintf(out, cap, "%s", b);
        break;
    case DYN_SUB:
        chan_name(w->channel, ch, sizeof ch);
        age[0] = '\0';
        if (w->changed_s && now >= w->changed_s) svc_mesh_fmt_age(age, sizeof age, now - w->changed_s);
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
    if (last && lv_tick_elaps(last) < 5000) return 0;
    last = lv_tick_get();
    unsigned expired = 0;
    const uint32_t now = now_s();
    for (int i = 0; i < s_dyn_n; i++) {
        if (!s_dyn[i].label) continue;
        const mesh_wp_t *w = mesh_wps_find(s_dyn[i].id);
        if (!w || !mesh_wp_active(w, now)) { expired |= 1u << s_dyn[i].view; continue; }
        char text[200];
        dyn_format(w, (dyn_kind_t)s_dyn[i].kind, text, sizeof text);
        const char *have = lv_label_get_text(s_dyn[i].label);
        if (!have || strcmp(have, text) != 0) lv_label_set_text(s_dyn[i].label, text);
    }
    return expired;
}

/* ---------------------------------------------------------------- helpers -- */

/* "hace 4 min". Coarse on purpose: a node heard eleven days ago is not usefully
 * different from one heard twelve, and the precision would imply we know more
 * than we do about a clock that only syncs when a GNSS fix lands. */
static void ago(char *out, size_t cap, uint32_t then_s, uint32_t now_s)
{
    if (then_s == 0 || now_s < then_s) { snprintf(out, cap, "—"); return; }
    const uint32_t d = now_s - then_s;
    if (d < 90)        snprintf(out, cap, "%us", (unsigned)d);
    else if (d < 5400) snprintf(out, cap, "%um", (unsigned)(d / 60));
    else if (d < 172800) snprintf(out, cap, "%uh", (unsigned)(d / 3600));
    else               snprintf(out, cap, "%ud", (unsigned)(d / 86400));
}

/* "2 saltos" / "directo" / "—". Never "0 saltos": mesh_header_hops_away()
 * reports -1 for a sender that did not tell us, and showing that as zero would
 * claim a direct neighbour we cannot claim. */
static void hops_text(char *out, size_t cap, int hops)
{
    if (hops < 0)      snprintf(out, cap, "%s", M(M_UNKNOWN));
    else if (hops == 0) snprintf(out, cap, "%s", M(M_DIRECTLNK));
    else if (hops == 1) snprintf(out, cap, "1 %s", M(M_HOP));
    else                snprintf(out, cap, "%d %s", hops, M(M_HOPS));
}

static lv_obj_t *row_card(lv_obj_t *parent)
{
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_set_width(c, LV_PCT(100));
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    /* §2's floor, once for both lists: conversations and nodes share this. */
    lv_obj_set_style_min_height(c, OS_ROW_MIN, LV_PART_MAIN);
    lv_obj_set_style_bg_color(c, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_border_width(c, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(c, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_all(c, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_row(c, 2, LV_PART_MAIN);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    /* Centred on the MAIN axis, which in a column is the vertical one — the
     * 96 px floor above gives a two-line card slack it did not have, and
     * without this the text sits at the top of it. */
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);
    lv_obj_set_style_text_font(c, &aether_font_26, LV_PART_MAIN);   /* §7: body */
    lv_obj_set_scrollable(c, false);
    return c;
}

static lv_obj_t *line(lv_obj_t *parent, const char *text, uint32_t colour)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_color(l, lv_color_hex(colour), LV_PART_MAIN);
    return l;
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
 * Returns the glyph and writes its colour out. Never NULL. */
static const char *state_icon(const mesh_hist_t *m, uint32_t *colour)
{
    switch (m->state) {
        case MESH_MSG_SENDING:
            *colour = 0x8a949e;
            return AETHER_SYM_CLOCK;
        case MESH_MSG_DELIVERED:
            if (m->conv.dm) { *colour = 0x2f9e44; return AETHER_SYM_CHECK_ALL; }
            *colour = 0x8a949e;
            return AETHER_SYM_CHECK;
        default:
            *colour = 0xe5484d;
            return AETHER_SYM_CLOSE;
    }
}

/* The glyph as a label in the icon face. The text font has no tick in it. */
static lv_obj_t *state_label(lv_obj_t *parent, const mesh_hist_t *m)
{
    uint32_t colour = 0x8a949e;
    const char *sym = state_icon(m, &colour);
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, sym);
    lv_obj_set_style_text_font(l, &aether_icons_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), LV_PART_MAIN);
    return l;
}

static void empty(lv_obj_t *root, const char *what, const char *why)
{
    /* "Empty" and "broken" look identical on a radio. Saying the radio is on is
     * the difference between waiting and going to look for a fault. */
    lv_obj_t *c = row_card(root);
    line(c, what, 0xe6edf3);
    lv_obj_t *l = line(c, why, 0x6e7681);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
}

/* ---------------------------------------------------- the conversations -- */

/* Which conversations have anything in them, newest first. Built on demand
 * rather than kept: there are at most eight channels plus a handful of
 * directs, and a cached index is one more thing to invalidate. */
#define CONV_MAX 24
static mesh_conv_t s_conv[CONV_MAX];
static int         s_conv_n;

static bool conv_wanted(const mesh_conv_t *c)
{
    if (s_tab == 1) return !c->dm;
    if (s_tab == 2) return c->dm;
    return true;
}

static void collect_convs(void)
{
    s_conv_n = 0;
    /* Newest message first, so walking the history backwards gives the order
     * the list wants without a sort. */
    for (int i = mesh_msgs_count() - 1; i >= 0 && s_conv_n < CONV_MAX; i--) {
        const mesh_hist_t *m = mesh_msgs_at(i);
        if (m->reaction || !conv_wanted(&m->conv)) continue;
        bool seen = false;
        for (int k = 0; k < s_conv_n; k++) {
            if (mesh_conv_same(&s_conv[k], &m->conv)) { seen = true; break; }
        }
        if (!seen) s_conv[s_conv_n++] = m->conv;
    }

    /* AND EVERY CHANNEL WE ARE ON, TALKING OR NOT.
     *
     * This walked the message history and nothing else, so a channel joined a
     * minute ago was invisible until somebody else spoke on it -- which is
     * exactly backwards: the reason to add a channel is usually to say the
     * first thing on it. Appended after the ones with traffic, so the busy
     * conversations still come first. */
    if (s_tab != 2) {
        for (int i = 0; i < MESH_CHANNEL_SLOTS && s_conv_n < CONV_MAX; i++) {
            if (!s_cfg.channels[i].enabled) continue;
            const mesh_conv_t ch = { .dm = false, .channel = (uint8_t)i, .node = 0 };
            if (!conv_wanted(&ch)) continue;
            bool seen = false;
            for (int k = 0; k < s_conv_n; k++) {
                if (mesh_conv_same(&s_conv[k], &ch)) { seen = true; break; }
            }
            if (!seen) s_conv[s_conv_n++] = ch;
        }
    }
}

static const mesh_hist_t *last_in(const mesh_conv_t *c)
{
    for (int i = mesh_msgs_count() - 1; i >= 0; i--) {
        const mesh_hist_t *m = mesh_msgs_at(i);
        if (!m->reaction && mesh_conv_same(&m->conv, c)) return m;
    }
    return NULL;
}

static void conv_title(const mesh_conv_t *c, char *out, size_t cap)
{
    if (!c->dm) {
        const char *nm = (c->channel < MESH_CHANNEL_SLOTS)
                             ? mesh_channel_effective_name(&s_cfg.channels[c->channel])
                             : "";
        snprintf(out, cap, "#%s", nm[0] ? nm : "?");
        return;
    }
    const mesh_node_t *n = mesh_nodedb_find(c->node);
    char buf[48];
    snprintf(out, cap, "%s", n ? mesh_nodedb_name(n, buf, sizeof buf) : "");
    if (out[0] == '\0') snprintf(out, cap, "!%08x", (unsigned)c->node);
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
    if (when_s == 0) { snprintf(out, cap, "--:--"); return; }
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
 * item keeps its sender label and senders_tick() repaints it in place.
 *
 * This used to be a separate array of 24, filled oldest first: in a window of
 * forty, the newest messages -- the ones on screen -- were the ones never
 * repainted. bubble() hands the label back here instead. */
static lv_obj_t *s_made_sender;

/* HOW MANY BUBBLES A THREAD BUILDS AT ONCE.
 *
 * It used to build every message in the conversation, and the store holds 300.
 * Each bubble is a container, a wrapped label and a state glyph, so opening a
 * busy channel meant several hundred objects laid out before the screen
 * appeared -- which is the slowness that was reported, and also why the view
 * did not reliably land on the newest message: the scroll was set before that
 * much wrapped text had settled on a height.
 *
 * The newest THREAD_PAGE are drawn on open; scrolling near the top inserts
 * THREAD_BATCH more above, without moving what is being read.
 *
 * Both sizes are measured, on V1 in landscape (2026-10-12): the pass that
 * opens a thread took 253 ms with 40 bubbles and 151 ms with 20; inserting 30
 * above held one LVGL pass for 172 ms, 10 for 82 ms -- against ~46 ms for a
 * plain scrolling frame on that panel. Most of it is laying out wrapped text,
 * so smaller batches, more often, are the cheaper stutter. */
#define THREAD_PAGE  20
#define THREAD_BATCH 10

static lv_timer_t *s_sender_timer;
static lv_timer_t *s_thread_timer;
static uint32_t    s_thread_rev;
static uint32_t    s_thread_wrev;

static void sender_text(char *out, size_t cap, uint32_t num, uint32_t when)
{
    char nm[48], clock[16];
    clock_text(clock, sizeof clock, when);
    const mesh_node_t *n = mesh_nodedb_find(num);
    if (n != NULL && (n->long_name[0] || n->short_name[0])) {
        snprintf(out, cap, "%s · %s", mesh_nodedb_name(n, nm, sizeof nm), clock);
    } else {
        snprintf(out, cap, "!%08x · %s", (unsigned)num, clock);
    }
}

static void senders_tick(lv_timer_t *t);

static lv_obj_t *wp_bubble(lv_obj_t *root, const mesh_wp_t *w, const mesh_hist_t *m);

/* One message, as one direct child of `root`, which is returned (NULL for a
 * reaction drawn as a chip on its original). The sender label, when there is
 * one to repaint, is left in s_made_sender. */
static lv_obj_t *bubble(lv_obj_t *root, const mesh_hist_t *m)
{
    s_made_sender = NULL;
    if (m->reaction && mesh_msgs_find(&s_open, m->reply_id)) return NULL;
    /* A pin shared in this chat, while it is still a pin we hold. Once it has
     * expired or been deleted the message is what it always was: its text. */
    if (m->wp_id) {
        const mesh_wp_t *w = mesh_wps_find(m->wp_id);
        if (w && mesh_wp_active(w, now_s())) return wp_bubble(root, w, m);
    }
    const bool mine = (m->from == 0);

    lv_obj_t *row = lv_obj_create(root);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(row, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START,
                          mine ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START,
                          mine ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START);
    lv_obj_set_scrollable(row, false);

    /* WHO AND WHEN, NOT WHO AND HOW FAR.
     *
     * This used to read "name · 3 saltos". The hop count belongs on the node
     * list, where it says something about the link; in a conversation it is
     * noise in the one place a clock is wanted, because a thread gets read
     * against somebody else's screen.
     *
     * And the fallback was "?", which is worse than useless -- every
     * unintroduced node looked like the same anonymous one. mesh_nodedb_name()
     * already falls back to Meshtastic's own "!49b66db0", which can at least be
     * read out loud against another device. */
    char when[16];
    clock_text(when, sizeof when, m->time_s);

    if (!mine && !s_open.dm) {
        char who[80];
        sender_text(who, sizeof who, m->from, m->time_s);
        lv_obj_t *l = line(row, who, 0x6e7681);
        lv_obj_set_width(l, LV_SIZE_CONTENT);
        s_made_sender = l;
    } else if (mine || s_open.dm) {
        /* Ours, or a direct where the name is already the title: the clock is
         * still the useful half. */
        lv_obj_t *l = line(row, when, 0x6e7681);
        lv_obj_set_width(l, LV_SIZE_CONTENT);
    }

    lv_obj_t *b = lv_obj_create(row);
    lv_obj_set_clickable(b, true);
    lv_obj_add_event_cb(b, bubble_long_cb, LV_EVENT_LONG_PRESSED,
                        (void *)(uintptr_t)m->id);
    /* Own bubbles are aligned to the right and have no sender row to tap.
     * A short tap opens their reply/reaction sheet as well as a long press. */
    if (mine)
        lv_obj_add_event_cb(b, bubble_long_cb, LV_EVENT_SHORT_CLICKED,
                            (void *)(uintptr_t)m->id);
    lv_obj_set_width(b, LV_PCT(78));
    lv_obj_set_height(b, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(b, lv_color_hex(mine ? 0x1f6feb : 0x161b22), LV_PART_MAIN);
    lv_obj_set_style_border_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(b, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_all(b, 9, LV_PART_MAIN);
    /* The quote, text and reactions are separate rows. Without a layout the
     * labels all start at the same origin and the emoji covers the message. */
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(b, 6, LV_PART_MAIN);
    lv_obj_set_scrollable(b, false);
    if (m->reply_id) {
        const mesh_hist_t *original = mesh_msgs_find(&s_open, m->reply_id);
        char quote[120];
        if (original) {
            const mesh_node_t *sender = mesh_nodedb_find(original->from);
            char nm[48];
            const char *who = original->from == 0 ? M(M_YOU) :
                sender ? mesh_nodedb_name(sender, nm, sizeof nm) : NULL;
            char fallback[16];
            if (!who) { snprintf(fallback, sizeof fallback, "!%08x", (unsigned)original->from); who = fallback; }
            snprintf(quote, sizeof quote, "↪ %s · %.65s", who, original->text);
        } else {
            snprintf(quote, sizeof quote, "↪ #%08x · %s", (unsigned)m->reply_id,
                     M(M_ORIGINAL_MISSING));
        }
        lv_obj_t *q = line(b, quote, 0x9ec5ff);
        lv_obj_set_width(q, LV_PCT(100));
    }
    lv_obj_t *t = lv_label_create(b);
    lv_label_set_text(t, m->text);
    lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(t, LV_PCT(100));
    lv_obj_set_style_text_color(t, lv_color_hex(0xe6edf3), LV_PART_MAIN);

    /* A reaction is a separate Meshtastic packet but reads as a chip on the
     * referenced message. Reactions whose original is missing use the compact
     * quoted bubble above so no received information disappears. */
    if (!m->reaction) {
        char glyphs[4][20] = {{0}};
        unsigned counts[4] = {0};
        int used = 0;
        for (int i = 0; i < mesh_msgs_count(); i++) {
            const mesh_hist_t *r = mesh_msgs_at(i);
            if (!r || !r->reaction || r->reply_id != m->id ||
                !mesh_conv_same(&r->conv, &s_open)) continue;
            int j = 0;
            for (; j < used; j++) if (!strcmp(glyphs[j], r->text)) break;
            if (j == used && used < 4) {
                size_t bytes = strnlen(r->text, sizeof glyphs[0] - 1);
                while (bytes && ((unsigned char)r->text[bytes] & 0xC0u) == 0x80u)
                    bytes--;
                memcpy(glyphs[used], r->text, bytes);
                glyphs[used][bytes] = '\0';
                used++;
            }
            if (j < 4) counts[j]++;
        }
        if (used) {
            lv_obj_t *chips = lv_obj_create(b);
            lv_obj_remove_style_all(chips);
            lv_obj_set_size(chips, LV_PCT(100), LV_SIZE_CONTENT);
            lv_obj_set_flex_flow(chips, LV_FLEX_FLOW_ROW_WRAP);
            lv_obj_set_style_pad_column(chips, 6, LV_PART_MAIN);
            lv_obj_set_style_pad_row(chips, 4, LV_PART_MAIN);
            lv_obj_set_clickable(chips, false);
            lv_obj_set_scrollable(chips, false);
            for (int j = 0; j < used; j++) {
                char chip[40];
                snprintf(chip, sizeof chip, "%.19s %u", glyphs[j], counts[j]);
                lv_obj_t *c = lv_label_create(chips);
                lv_label_set_text(c, chip);
                lv_obj_set_style_text_color(c, lv_color_hex(0xb8d8ff), LV_PART_MAIN);
                lv_obj_set_style_bg_color(c, lv_color_hex(0x2b3f59), LV_PART_MAIN);
                lv_obj_set_style_bg_opa(c, LV_OPA_COVER, LV_PART_MAIN);
                lv_obj_set_style_radius(c, 7, LV_PART_MAIN);
                lv_obj_set_style_pad_hor(c, 7, LV_PART_MAIN);
                lv_obj_set_style_pad_ver(c, 3, LV_PART_MAIN);
            }
        }
    }

    /* THE GATE, per message. Three states and not two: an outgoing message that
     * only ever said "sent" would be claiming something the mesh never told
     * us. Now a glyph rather than a sentence -- see state_icon(). */
    if (!mine) return row;
    lv_obj_t *f = state_label(row, m);
    lv_obj_set_width(f, LV_SIZE_CONTENT);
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
    lv_obj_t *row = lv_obj_create(root);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(row, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START,
                          mine ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START,
                          mine ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START);
    lv_obj_set_scrollable(row, false);

    if (!mine && !(m && s_open.dm)) {
        char who[80];
        sender_text(who, sizeof who, from, when);
        lv_obj_t *l = line(row, who, 0x6e7681);
        lv_obj_set_width(l, LV_SIZE_CONTENT);
        s_made_sender = l;
    } else {
        char clock[16];
        clock_text(clock, sizeof clock, when);
        lv_obj_t *l = line(row, clock, 0x6e7681);
        lv_obj_set_width(l, LV_SIZE_CONTENT);
    }

    lv_obj_t *b = lv_obj_create(row);
    lv_obj_set_clickable(b, true);
    lv_obj_add_event_cb(b, wp_bubble_cb, LV_EVENT_SHORT_CLICKED, (void *)(uintptr_t)w->id);
    lv_obj_set_width(b, LV_PCT(90));
    lv_obj_set_height(b, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(b, lv_color_hex(mine ? 0x1f3b63 : 0x161b22), LV_PART_MAIN);
    lv_obj_set_style_border_color(b, lv_color_hex(0x8957e5), LV_PART_MAIN);
    lv_obj_set_style_border_width(b, 2, LV_PART_MAIN);
    lv_obj_set_style_radius(b, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_all(b, 10, LV_PART_MAIN);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(b, 6, LV_PART_MAIN);
    lv_obj_set_scrollable(b, false);

    lv_obj_t *head = lv_obj_create(b);
    lv_obj_remove_style_all(head);
    lv_obj_set_size(head, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(head, 10, LV_PART_MAIN);
    lv_obj_set_clickable(head, false);
    lv_obj_set_scrollable(head, false);
    icon_slot(head, w->icon, 48, 40);
    lv_obj_t *nm = lv_label_create(head);
    lv_label_set_text(nm, w->name);
    lv_label_set_long_mode(nm, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(nm, 0);
    lv_obj_set_flex_grow(nm, 1);
    lv_obj_set_style_text_color(nm, lv_color_hex(0xe6edf3), LV_PART_MAIN);

    if (w->desc[0]) {
        lv_obj_t *d = line(b, w->desc, 0xaab6c4);
        lv_label_set_long_mode(d, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_style_text_font(d, &aether_font_20, LV_PART_MAIN);
    }
    char rel[64], exp[64], meta[160];
    const uint32_t now = now_s();
    svc_mesh_fmt_expiry(exp, sizeof exp, w->expire_s, now);
    if (svc_mesh_fmt_relative(rel, sizeof rel, w->lat, w->lon))
        snprintf(meta, sizeof meta, "%s · %s", rel, exp);
    else
        snprintf(meta, sizeof meta, "%s", exp);
    lv_obj_t *ml = line(b, meta, 0xaab6c4);
    lv_label_set_long_mode(ml, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(ml, &aether_font_20, LV_PART_MAIN);
    dyn_add(ml, w->id, DYN_META, VIEW_THREAD);
    if (!m && mine && w->tx != MESH_WP_TX_NONE) {
        lv_obj_t *s = line(b, wp_state_text(w->tx), wp_state_colour(w->tx));
        lv_obj_set_style_text_font(s, &aether_font_20, LV_PART_MAIN);
    }

    lv_obj_t *go = lv_button_create(b);
    lv_obj_set_size(go, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_bg_color(go, lv_color_hex(0x1f3b63), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(go, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(go, 10, LV_PART_MAIN);
    lv_obj_add_event_cb(go, wp_bubble_map_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)w->id);
    lv_obj_t *gl = lv_label_create(go);
    lv_label_set_text(gl, M(M_SHOW_MAP));
    lv_obj_center(gl);

    /* Delivery, as a glyph under the bubble, the way a direct message shows it. */
    if (m && mine) {
        lv_obj_t *f = state_label(row, m);
        lv_obj_set_width(f, LV_SIZE_CONTENT);
    }
    return row;
}

#define TL_MAX (MESH_MSGS_MAX + MESH_WPS_MAX)
#define AT_BOTTOM_PX 24      /* this close to the end counts as reading the end */

typedef struct {
    uint32_t id;        /* message packet id, or waypoint id */
    uint32_t from;
    uint32_t when;
    uint32_t sig;       /* everything its drawing depends on */
    int16_t  at;        /* index in the message store, valid until it next moves */
    bool     wp;        /* a channel pin rather than a message */
    bool     received;  /* somebody else's message, the kind that is unread */
} tl_entry_t;

typedef struct {
    tl_entry_t e;
    lv_obj_t  *obj;     /* its row, a direct child of the feed */
    lv_obj_t  *sender;  /* repainted when a name arrives; NULL when there is none */
} th_item_t;

EXT_RAM_BSS_ATTR static tl_entry_t s_tl[TL_MAX];
EXT_RAM_BSS_ATTR static th_item_t  s_items[TL_MAX];
static int         s_tl_n;
static int         s_items_n;
static int         s_first;          /* timeline index of s_items[0] */
static tl_entry_t  s_div;            /* first unread when the thread was opened */
static bool        s_div_set;
static lv_obj_t   *s_div_obj;
static lv_obj_t   *s_head;           /* "loading earlier" / "start of the conversation" */
static lv_obj_t   *s_jump, *s_jump_badge;
static int         s_jump_new;       /* received while the reader was elsewhere */
static tl_entry_t  s_jump_to;        /* the first of them */
static lv_timer_t *s_load_timer;
static bool        s_th_busy;        /* our own scrolling is not the reader's */

static lv_obj_t *s_compose, *s_tx_err, *s_thread_root, *s_compose_bar, *s_share_btn;
static void share_open_cb(lv_event_t *e);

static void reply_preview_update(void)
{
    if (!s_reply_preview) return;
    if (!s_reply_id) { lv_obj_set_hidden(s_reply_preview, true); return; }
    const mesh_hist_t *m = mesh_msgs_find(&s_open, s_reply_id);
    char text[100];
    if (m) snprintf(text, sizeof text, "↪ %.72s   ×", m->text);
    else snprintf(text, sizeof text, "↪ #%08x   ×", (unsigned)s_reply_id);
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
 * Three callbacks used to find the view root by walking up exactly two parents
 * from the widget that was tapped, and that only works while nobody changes the
 * nesting. Adding rows to these screens changed it, and the unpin button then
 * cleaned and redrew into whatever object happened to be two levels up -- which
 * put a node detail on top of the home screen, reported with a photograph.
 *
 * A root that is handed to on_create() does not need to be inferred from the
 * tree afterwards. */
static void thread_sync(void);
static void thread_to_bottom(lv_anim_enable_t anim);

static lv_obj_t *s_main_root;      /* the tab screen */
static lv_obj_t *s_detail_root;    /* the node detail */

static void send_cb(lv_event_t *e)
{
    (void)e;
    if (!s_compose) return;
    const char *t = lv_textarea_get_text(s_compose);
    if (t == NULL || t[0] == '\0') return;

    const svc_mesh_tx_t r = svc_mesh_send_text_ref(&s_open, t, s_reply_id, false);
    if (r == SVC_MESH_TX_OK) {
        s_reply_id = 0;
        reply_preview_update();
        lv_textarea_set_text(s_compose, "");
        if (s_tx_err) lv_label_set_text(s_tx_err, "");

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
    if (s_tx_err) {
        lv_label_set_text(s_tx_err,
            r == SVC_MESH_TX_NO_RADIO   ? M(M_TX_NORADIO)
          : r == SVC_MESH_TX_BUSY       ? M(M_TX_BUSY)
          : r == SVC_MESH_TX_DUTY_SPENT ? M(M_TX_DUTY)
          : r == SVC_MESH_TX_NO_CHANNEL ? M(M_TX_NOCHANNEL)
          : r == SVC_MESH_TX_NO_KEY     ? M(M_DM_WAITKEY)
                                        : M(M_TX_LONG));
    }
}

/* The compose bar is the last child of a column, so padding at the bottom of
 * the root lifts it -- and the feed above it shrinks to match, which is what
 * keeps the newest message visible while somebody types a reply to it. */
static void thread_kb_cb(int32_t height)
{
    if (s_thread_root == NULL) return;
    lv_obj_t *root = lv_obj_get_parent(s_thread_root);
    if (root == NULL) return;

    /* PAD BY THE OVERLAP, NOT BY THE KEYBOARD.
     *
     * The first version padded by the keyboard's full height, which left a
     * visible band of nothing between the input and the keys -- the root
     * already ends above the bottom of the screen, so most of that padding was
     * clearing space that was never covered.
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
        if (pad < 0) pad = 0;
    }
    lv_obj_set_style_pad_bottom(root, 10 + pad, LV_PART_MAIN);
    lv_obj_update_layout(root);
    lv_obj_scroll_to_y(s_thread_root, LV_COORD_MAX, LV_ANIM_OFF);
}

static void thread_gone(lv_event_t *e)
{
    (void)e;
    os_input_set_kb_cb(NULL);       /* the screen is going; stop calling it */
    if (s_sender_timer) { lv_timer_delete(s_sender_timer); s_sender_timer = NULL; }
    if (s_thread_timer) { lv_timer_delete(s_thread_timer); s_thread_timer = NULL; }
    if (s_load_timer)   { lv_timer_delete(s_load_timer);   s_load_timer = NULL; }
    s_items_n = 0;
    s_head = s_jump = s_jump_badge = s_div_obj = NULL;
    s_thread_root = s_compose_bar = s_compose = s_tx_err = s_reply_preview = s_share_btn = NULL;
    s_reply_id = 0;
}

/* The reference svc_mesh posts notifications under. The two have to agree, so
 * the format lives in one sentence in each file and nowhere else. */
static void conv_ref(const mesh_conv_t *c, char *out, size_t cap)
{
    if (c->dm) snprintf(out, cap, "d%08x", (unsigned)c->node);
    else       snprintf(out, cap, "c%d", (int)c->channel);
}

/* ------------------------------------------------------------ the thread --
 *
 * THE THREAD IS A TIMELINE, AND IT CHANGES AT ITS ENDS.
 *
 * It used to be redrawn whole whenever the message store moved -- and the
 * store's revision is global, so a message on ANOTHER channel, or an
 * acknowledgement for another chat, cleaned out every bubble and dropped
 * whoever was reading back at the newest one, every 700 ms on a busy mesh.
 * "Show earlier" did the same: it widened the window, redrew it, and landed at
 * the bottom again.
 *
 * Now the conversation is laid out as one list, oldest first -- its messages,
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

static uint32_t mix(uint32_t h, uint32_t v) { return (h ^ v) * 16777619u; }

static uint32_t mix_str(uint32_t h, const char *s)
{
    while (*s) h = mix(h, (unsigned char)*s++);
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
    if (m->wp_id) {
        const mesh_wp_t *w = mesh_wps_find(m->wp_id);
        h = mix(h, (w && mesh_wp_active(w, now)) ? wp_sig(w) : 1u);
    }
    if (m->reply_id) h = mix(h, mesh_msgs_find(&s_open, m->reply_id) != NULL);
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
    if (s_open.dm) return 0;
    const uint32_t now = now_s();
    int n = 0;
    for (int i = 0; i < mesh_wps_count() && n < cap; i++) {
        const mesh_wp_t *w = mesh_wps_at(i);
        if (w && w->channel == s_open.channel && mesh_wp_active(w, now)) ids[n++] = w->id;
    }
    for (int i = 1; i < n; i++) {                    /* insertion sort, n <= 64 */
        const uint32_t id = ids[i];
        const mesh_wp_t *a = mesh_wps_find(id);
        const uint32_t ta = a->changed_s ? a->changed_s : UINT32_MAX;
        int j = i - 1;
        while (j >= 0) {
            const mesh_wp_t *b = mesh_wps_find(ids[j]);
            const uint32_t tb = b->changed_s ? b->changed_s : UINT32_MAX;
            if (tb <= ta) break;
            ids[j + 1] = ids[j];
            j--;
        }
        ids[j + 1] = id;
    }
    return n;
}

static tl_entry_t wp_entry(const mesh_wp_t *w)
{
    return (tl_entry_t){.id = w->id, .from = w->from, .when = w->changed_s,
                        .sig = wp_sig(w), .at = -1, .wp = true};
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
    int wi = 0, n = 0;
    for (int i = 0; i < count && n < TL_MAX; i++) {
        const mesh_hist_t *m = mesh_msgs_at(i);
        if (m == NULL || !mesh_conv_same(&m->conv, &s_open) ||
            (m->reaction && mesh_msgs_find(&s_open, m->reply_id))) continue;
        for (; wi < wn && n < TL_MAX; wi++) {
            const mesh_wp_t *w = mesh_wps_find(wids[wi]);
            if (w && (!w->changed_s || w->changed_s > m->time_s)) break;
            if (w) s_tl[n++] = wp_entry(w);
        }
        if (n >= TL_MAX) break;
        s_tl[n++] = (tl_entry_t){
            .id = m->id, .from = m->from, .when = m->time_s, .sig = msg_sig(m, now),
            .at = (int16_t)i, .wp = false,
            .received = (m->state == MESH_MSG_RECEIVED && !m->reaction)};
    }
    for (; wi < wn && n < TL_MAX; wi++) {
        const mesh_wp_t *w = mesh_wps_find(wids[wi]);
        if (w) s_tl[n++] = wp_entry(w);
    }
    s_tl_n = n;

    /* A reaction changes how its original is drawn. */
    for (int i = 0; i < count; i++) {
        const mesh_hist_t *r = mesh_msgs_at(i);
        if (r == NULL || !r->reaction || !mesh_conv_same(&r->conv, &s_open)) continue;
        for (int k = n - 1; k >= 0; k--) {
            if (s_tl[k].wp || s_tl[k].id != r->reply_id) continue;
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
    if (e->wp) {
        const mesh_wp_t *w = mesh_wps_find(e->id);
        if (w) row = wp_bubble(s_thread_root, w, NULL);
    } else {
        const mesh_hist_t *m = mesh_msgs_at(e->at);
        if (m) row = bubble(s_thread_root, m);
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
        s_div_obj = line(s_thread_root, M(M_NEWLINE), 0xe8590c);
        lv_obj_set_style_text_align(s_div_obj, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(s_div_obj, 6, LV_PART_MAIN);
        if (pos >= 0) lv_obj_move_to_index(s_div_obj, pos++);
        added++;
    }
    tl_draw(ti, it);
    if (pos >= 0) lv_obj_move_to_index(it->obj, pos);
    return added + 1;
}

static void senders_tick(lv_timer_t *t)
{
    (void)t;
    for (int k = 0; k < s_items_n; k++) {
        lv_obj_t *l = s_items[k].sender;
        if (l == NULL) continue;
        char want[80];
        sender_text(want, sizeof want, s_items[k].e.from, s_items[k].e.when);
        if (strcmp(lv_label_get_text(l), want) != 0) lv_label_set_text(l, want);
    }
}

static void head_update(void)
{
    if (s_head == NULL) return;
    lv_obj_set_hidden(s_head, s_tl_n == 0);
    lv_label_set_text(s_head, s_first > 0 ? M(M_LOADING_OLDER) : M(M_CONV_START));
}

/* The bottom, measured after the layout rather than asked for as LV_COORD_MAX:
 * wrapped labels that have not settled on a height leave a long thread short of
 * its end otherwise. */
static void thread_to_bottom(lv_anim_enable_t anim)
{
    lv_obj_t *feed = s_thread_root;
    if (feed == NULL) return;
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
    for (int k = 0; k < s_items_n; k++) if (tl_same(&s_items[k].e, e)) return &s_items[k];
    return NULL;
}

/* THE WAY BACK DOWN, the way a phone messenger has it: a round button in the
 * corner as soon as the end is more than a screen away, with a count when
 * messages arrived while the reader was up there. The count clears once the end
 * is reached, or on the tap that goes to the first of them. */
static void jump_update(void)
{
    if (s_jump == NULL || s_thread_root == NULL) return;
    const int32_t below = lv_obj_get_scroll_bottom(s_thread_root);
    if (below <= AT_BOTTOM_PX) s_jump_new = 0;
    const bool show = s_jump_new > 0 || below > lv_obj_get_height(s_thread_root);
    lv_obj_set_hidden(s_jump, !show);
    lv_obj_set_hidden(s_jump_badge, s_jump_new == 0);
    if (s_jump_new > 0) {
        char n[8];
        snprintf(n, sizeof n, "%d", s_jump_new > 99 ? 99 : s_jump_new);
        if (strcmp(lv_label_get_text(s_jump_badge), n) != 0) lv_label_set_text(s_jump_badge, n);
    }
}

static void thread_render(int first);

static void jump_cb(lv_event_t *e)
{
    (void)e;
    if (s_thread_root == NULL) return;
    const th_item_t *to = s_jump_new > 0 ? item_find(&s_jump_to) : NULL;
    s_jump_new = 0;
    if (to != NULL) {
        lv_obj_scroll_to_y(s_thread_root, lv_obj_get_y(to->obj), LV_ANIM_ON);
    } else if (s_items_n > 2 * THREAD_PAGE) {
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
    lv_obj_set_size(s_jump, OS_CHIP_H, OS_CHIP_H);
    lv_obj_set_style_pad_all(s_jump, 0, LV_PART_MAIN);  /* the badge aligns to the edge */
    lv_obj_set_ext_click_area(s_jump, OS_CHIP_EXT);
    lv_obj_set_style_radius(s_jump, OS_CHIP_H / 2, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_jump, lv_color_hex(0x21262d), LV_PART_MAIN);
    lv_obj_set_style_border_color(s_jump, lv_color_hex(0x30363d), LV_PART_MAIN);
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
    lv_obj_set_style_line_color(chev, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    lv_obj_center(chev);

    s_jump_badge = lv_label_create(s_jump);
    lv_obj_set_style_text_font(s_jump_badge, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_jump_badge, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_set_style_text_align(s_jump_badge, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_jump_badge, lv_color_hex(0xe5484d), LV_PART_MAIN);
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
    lv_obj_clean(feed);
    s_div_obj = NULL;
    s_items_n = 0;

    s_head = lv_label_create(feed);
    lv_obj_set_width(s_head, LV_PCT(100));
    lv_obj_set_style_text_align(s_head, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_head, lv_color_hex(0x8a949e), LV_PART_MAIN);
    lv_obj_set_style_pad_ver(s_head, (OS_CHIP_H - 26) / 2, LV_PART_MAIN);

    if (first > s_tl_n) first = s_tl_n;
    s_first = first > 0 ? first : 0;
    for (int i = s_first; i < s_tl_n; i++) item_place(i, &s_items[s_items_n++], -1);
    jump_make();
    head_update();
    s_th_busy = false;
}

/* Whatever was at the top of the screen, and how far down it was. */
typedef struct { tl_entry_t e; int32_t off; bool ok; } th_anchor_t;

static th_anchor_t anchor_take(void)
{
    th_anchor_t a = {0};
    lv_obj_update_layout(s_thread_root);
    const int32_t top = lv_obj_get_scroll_y(s_thread_root);
    for (int k = 0; k < s_items_n; k++) {
        lv_obj_t *o = s_items[k].obj;
        if (lv_obj_get_y(o) + lv_obj_get_height(o) <= top) continue;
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

/* Reading it is what marks it read -- and the service is told, because the mark
 * has to reach the card. Without this the badge came back at the next launch
 * with its old number.
 *
 * AND THE NOTIFICATION GOES, because it has now been seen. It used to survive
 * being read whenever the thread was reached by hand rather than by tapping the
 * banner -- os_notify_take_ref() only clears the one that OPENED the app. A
 * notification that outlives reading is one nobody trusts afterwards. */
static void thread_mark_read(void)
{
    mesh_msgs_mark_read(&s_open, now_s());
    svc_mesh_touch();
    char ref[24];
    conv_ref(&s_open, ref, sizeof ref);
    os_notify_drop_ref("meshtastic", ref);
    svc_mesh_refresh_notifications();
}

static void load_check(void);

/* Brings what is drawn up to date with the store, touching only what changed. */
static void thread_sync(void)
{
    lv_obj_t *feed = s_thread_root;
    if (feed == NULL) return;
    tl_build();

    /* Where the drawn run now starts, and whether it is still all there. */
    int f = -1;
    if (s_items_n > 0) {
        for (int i = 0; i < s_tl_n; i++) {
            if (tl_same(&s_tl[i], &s_items[0].e)) { f = i; break; }
        }
    }
    bool intact = s_items_n > 0 && f >= 0 && f + s_items_n <= s_tl_n;
    for (int k = 0; intact && k < s_items_n; k++) intact = tl_same(&s_tl[f + k], &s_items[k].e);

    const bool at_bottom = thread_at_bottom();
    const th_anchor_t anchor = anchor_take();
    const int32_t y = lv_obj_get_scroll_y(feed);

    if (!intact) {
        /* Something left the middle (a pin lapsed, a reaction found its
         * original, the store dropped its oldest): redraw the same depth. */
        int first = f >= 0 ? f : s_tl_n - (s_items_n > 0 ? s_items_n : THREAD_PAGE);
        thread_render(first);
        if (at_bottom) thread_to_bottom(LV_ANIM_OFF);
        else           anchor_restore(&anchor, y);
        jump_update();
        load_check();
        return;
    }

    s_th_busy = true;
    s_first = f;
    bool moved = false;
    for (int k = 0; k < s_items_n; k++) {
        th_item_t *it = &s_items[k];
        if (it->e.sig == s_tl[f + k].sig) continue;
        lv_obj_t *old = it->obj;
        const int32_t pos = lv_obj_get_index(old);
        tl_draw(f + k, it);
        lv_obj_move_to_index(it->obj, pos);
        lv_obj_delete(old);
        moved = true;
    }
    int fresh = 0;
    const int was = s_items_n;
    for (int i = f + s_items_n; i < s_tl_n; i++) {
        if (s_tl[i].received) {
            if (fresh == 0 && s_jump_new == 0) s_jump_to = s_tl[i];
            fresh++;
        }
        item_place(i, &s_items[s_items_n++], -1);
    }
    const bool added = s_items_n > was;
    if (added) lv_obj_move_foreground(s_jump);   /* rows appended after it would cover it */
    head_update();

    if (at_bottom && added) {
        thread_to_bottom(LV_ANIM_ON);
    } else if (moved || added) {
        anchor_restore(&anchor, y);
        s_jump_new += fresh;
    }
    s_th_busy = false;
    jump_update();
    if (fresh > 0) thread_mark_read();
}

/* THE OLDER ONES COME IN ABOVE, AND WHAT IS BEING READ DOES NOT MOVE.
 *
 * The row that was first keeps the distance from the top of the screen it had:
 * the scroll grows by exactly the height inserted above it. */
static void thread_load_older(void)
{
    lv_obj_t *feed = s_thread_root;
    if (feed == NULL) return;
    thread_sync();                      /* the store may have moved since the tick */
    if (s_first <= 0 || s_items_n == 0) { head_update(); return; }

    s_th_busy = true;
    lv_obj_update_layout(feed);
    lv_obj_t *anchor = s_items[0].obj;
    const int32_t off = lv_obj_get_y(anchor) - lv_obj_get_scroll_y(feed);
    const int from = s_first > THREAD_BATCH ? s_first - THREAD_BATCH : 0;
    const int add = s_first - from;
    memmove(&s_items[add], &s_items[0], (size_t)s_items_n * sizeof s_items[0]);
    int32_t pos = 1;                    /* after the head */
    for (int k = 0; k < add; k++) pos += item_place(from + k, &s_items[k], pos);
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
    if (s_thread_root == NULL || s_first <= 0 || s_load_timer != NULL) return;
    if (lv_obj_get_scroll_y(s_thread_root) >= lv_obj_get_height(s_thread_root)) return;
    s_load_timer = lv_timer_create(load_timer_cb, 0, NULL);
    if (s_load_timer) lv_timer_set_repeat_count(s_load_timer, 1);
}

static void feed_scroll_cb(lv_event_t *e)
{
    (void)e;
    if (s_th_busy) return;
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
        for (int i = 0; i < s_tl_n; i++) received += s_tl[i].received;
        const int first_unread = received - unread;
        for (int i = 0, r = 0; i < s_tl_n; i++) {
            if (!s_tl[i].received) continue;
            if (r++ == first_unread) { div_at = i; break; }
        }
    }
    if (div_at >= 0) { s_div = s_tl[div_at]; s_div_set = true; }

    int first = s_tl_n - THREAD_PAGE;
    if (div_at >= 0 && first > div_at - 1) first = div_at - 1;
    thread_render(first);

    lv_obj_update_layout(feed);
    const int32_t end = lv_obj_get_scroll_y(feed) + lv_obj_get_scroll_bottom(feed);
    if (s_div_obj != NULL && lv_obj_get_y(s_div_obj) < end) {
        s_th_busy = true;
        lv_obj_scroll_to_y(feed, lv_obj_get_y(s_div_obj), LV_ANIM_OFF);
        s_th_busy = false;
        const int32_t fold = lv_obj_get_y(s_div_obj) + lv_obj_get_height(feed);
        for (int k = 0; k < s_items_n; k++) {
            if (!s_items[k].e.received || lv_obj_get_y(s_items[k].obj) < fold) continue;
            if (s_jump_new++ == 0) s_jump_to = s_items[k].e;
        }
    } else {
        thread_to_bottom(LV_ANIM_OFF);
    }
    thread_mark_read();
    jump_update();
    load_check();
}

/* Redraws an open thread when the store moves under it. thread_sync() compares
 * before it touches anything, so a revision that belonged to another chat costs
 * a walk of the store and nothing on screen. */
static void thread_live_tick(lv_timer_t *t)
{
    (void)t;
    if (s_thread_root == NULL) return;
    if (mesh_msgs_revision() == s_thread_rev && mesh_wps_revision() == s_thread_wrev) return;
    thread_sync();
    /* AFTER the sync, not before. Marking the conversation read is itself a
     * change to the store -- so recording the revision first would leave our
     * own write looking like news and walk the thread every tick, for ever. */
    s_thread_rev = mesh_msgs_revision();
    s_thread_wrev = mesh_wps_revision();
}

static void thread_create(lv_obj_t *root)
{
    s_reply_id = 0;
    lv_obj_add_event_cb(root, thread_gone, LV_EVENT_DELETE, NULL);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 8, LV_PART_MAIN);

    /* THE MESSAGES SCROLL, THE COMPOSE BAR DOES NOT.
     *
     * The bubbles used to go straight into the view root, which does not
     * scroll: a conversation longer than the screen simply had its older half
     * off the top with no way to reach it. They go in their own container now,
     * which takes the leftover height and scrolls vertically, and the compose
     * bar sits outside it so it stays put and stays reachable however long the
     * thread gets. */
    lv_obj_t *feed = lv_obj_create(root);
    lv_obj_set_width(feed, LV_PCT(100));
    lv_obj_set_flex_grow(feed, 1);
    lv_obj_set_style_bg_opa(feed, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(feed, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(feed, 0, LV_PART_MAIN);
    os_corner_list_end(feed, 0);
    lv_obj_set_style_pad_row(feed, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(feed, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(feed, LV_DIR_VER);
    lv_obj_add_event_cb(feed, feed_scroll_cb, LV_EVENT_SCROLL, NULL);
    s_thread_root = feed;

    /* FOUR SENTENCES REPLACED BY A DISABLED BUTTON.
     *
     * They explained, at the top of every direct thread, which of two kinds of
     * encryption this one would get and who could read it. All four described a
     * situation that can no longer arise: a direct message without the other
     * node's key is not weaker now, it is REFUSED -- upstream drops it as a
     * "legacy DM" and it reaches nobody. Sending one anyway and narrating the
     * consequence is worse than not offering it, so the compose bar goes
     * unavailable and says why in one line. See compose_enable(). */

    os_input_set_kb_cb(thread_kb_cb);
    /* Three seconds: a name that appears is not urgent, and a timer that runs
     * more often than the screen changes is just work. */
    s_sender_timer = lv_timer_create(senders_tick, 3000, NULL);
    if (s_thread_timer == NULL)
        s_thread_timer = lv_timer_create(thread_live_tick, 700, NULL);

    /* --- writing one -----------------------------------------------------
     *
     * NOTHING LEAVES THE ANTENNA THAT SOMEBODY DID NOT ASK FOR. This is the
     * first thing in the project that transmits, and it does so only on a tap.
     * The radio gate in Settings still governs whether it may, the duty-cycle
     * budget still governs whether it can, and both say no by returning a
     * REASON -- shown under the field rather than swallowed, because a message
     * that silently did not go is worse than one that visibly did not. */
    s_reply_preview = lv_label_create(root);
    lv_obj_set_width(s_reply_preview, LV_PCT(100));
    lv_label_set_long_mode(s_reply_preview, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_color(s_reply_preview, lv_color_hex(0x9ec5ff), LV_PART_MAIN);
    lv_obj_set_clickable(s_reply_preview, true);
    lv_obj_set_hidden(s_reply_preview, true);
    lv_obj_add_event_cb(s_reply_preview, reply_cancel_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bar = lv_obj_create(root);
    s_compose_bar = bar;
    lv_obj_set_size(bar, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(bar, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(bar, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(bar, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(bar, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(bar, false);

    /* SHARE A WAYPOINT, in a direct chat only. The recipients of a private pin
     * are exactly the conversations that already exist -- a share is a message,
     * and never the way a conversation begins. */
    if (s_open.dm) {
        s_share_btn = lv_button_create(bar);
        lv_obj_set_size(s_share_btn, OS_CHIP_H, OS_CHIP_H);
        lv_obj_set_ext_click_area(s_share_btn, OS_CHIP_EXT);
        lv_obj_set_style_radius(s_share_btn, OS_CHIP_H / 2, LV_PART_MAIN);
        lv_obj_set_style_bg_color(s_share_btn, lv_color_hex(0x21262d), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(s_share_btn, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(s_share_btn, share_open_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *pl = lv_label_create(s_share_btn);
        lv_label_set_text(pl, "\xF0\x9F\x93\x8D");
        lv_obj_center(pl);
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
    /* After set_one_line(), which resets the height to content. */
    lv_obj_set_height(s_compose, OS_ROW_MIN);
    lv_textarea_set_placeholder_text(s_compose, M(M_COMPOSE));
    lv_textarea_set_max_length(s_compose, MESH_TEXT_MAX - 1);
    os_input_bind(s_compose);
    /* ENTER SENDS. The compose field is single-line, so the accessory
     * keyboard's Enter can only ever mean "done with this message" -- and
     * without this it meant nothing at all: os_input raises LV_EVENT_READY and
     * nobody was listening, so typing a message and pressing Enter looked like
     * a dead key. The Send button is still there for the drawn keyboard. */
    lv_obj_add_event_cb(s_compose, send_cb, LV_EVENT_READY, NULL);

    lv_obj_t *sb = lv_button_create(bar);
    lv_obj_set_height(sb, OS_CHIP_H);
    lv_obj_set_ext_click_area(sb, OS_CHIP_EXT);
    lv_obj_set_style_radius(sb, OS_CHIP_H / 2, LV_PART_MAIN);
    lv_obj_set_style_bg_color(sb, lv_color_hex(0x1f6feb), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(sb, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(sb, 16, LV_PART_MAIN);
    lv_obj_add_event_cb(sb, send_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *sl = lv_label_create(sb);
    lv_label_set_text(sl, M(M_SEND));
    lv_obj_set_style_text_color(sl, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_center(sl);

    s_tx_err = lv_label_create(root);
    lv_label_set_text(s_tx_err, "");
    lv_label_set_long_mode(s_tx_err, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_tx_err, LV_PCT(100));
    lv_obj_set_style_text_color(s_tx_err, lv_color_hex(0xe8590c), LV_PART_MAIN);

    /* A DIRECT MESSAGE WITHOUT THEIR KEY CANNOT BE SENT, so it is not offered.
     *
     * It used to be sent with the channel key and explained away in three
     * lines of small print. That explanation described a message which, on any
     * current firmware, is DISCARDED at the far end -- upstream calls it a
     * legacy DM and drops it before anyone sees it. Offering a button that
     * produces a message nobody receives, and describing the privacy of a
     * thing that never arrives, is worse than not offering it.
     *
     * We learn the key from their NodeInfo, so this clears itself: the request
     * below asks for one, and re-entering the thread finds it. */
    if (s_open.dm && !svc_mesh_can_dm(s_open.node)) {
        lv_obj_add_state(sb, LV_STATE_DISABLED);
        lv_obj_add_state(s_compose, LV_STATE_DISABLED);
        if (s_share_btn) lv_obj_add_state(s_share_btn, LV_STATE_DISABLED);
        lv_textarea_set_placeholder_text(s_compose, "");
        lv_label_set_text(s_tx_err, M(M_DM_WAITKEY));
        /* Asking costs one small packet and is the only way out of this
         * state. Their reply carries the key. */
        svc_mesh_request_nodeinfo(s_open.node);
    }

    /* The bubbles last, once the compose bar and the line under it exist: where
     * the thread opens is worked out from the feed's height, and that is the
     * height left over by them. A thread that opened at its oldest message would
     * make somebody scroll past a month to read a reply. */
    thread_open();
    /* Taken after the open for the reason given in thread_live_tick(). */
    s_thread_rev = mesh_msgs_revision();
    s_thread_wrev = mesh_wps_revision();
}

static void conv_open_cb(lv_event_t *e)
{
    if (os_list_click_blocked(s_list, e)) return;
    const int index = (int)(intptr_t)lv_event_get_user_data(e);
    if (index < 0 || index >= s_conv_n) return;
    s_open = s_conv[index];

    static char title[64];
    conv_title(&s_open, title, sizeof title);
    const os_view_t v = {.on_create = thread_create};
    os_view_push(&v);
}

static void conv_delete_cb(lv_event_t *e)
{
    if (os_list_click_blocked(s_list, e)) return;
    const int index = (int)(intptr_t)lv_event_get_user_data(e);
    if (index < 0 || index >= s_conv_n || !s_conv[index].dm) return;
    const mesh_conv_t conv = s_conv[index];
    mesh_msgs_forget(&conv);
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
    if (s_main_root) rebuild(s_main_root);
}

static void conv_long_cb(lv_event_t *e)
{
    const int index = (int)(intptr_t)lv_event_get_user_data(e);
    if (index < 0 || index >= s_conv_n) return;
    s_alert_conv = s_conv[index];
    lv_obj_t *sheet = os_modal_open(OS_MODAL_SHEET);
    char title[64];
    conv_title(&s_alert_conv, title, sizeof title);
    line(sheet, title, 0xe6edf3);
    lv_obj_t *button = lv_button_create(sheet);
    lv_obj_set_width(button, LV_PCT(100));
    lv_obj_set_height(button, OS_ROW_MIN);
    lv_obj_add_event_cb(button, conv_alert_toggle_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *label = lv_label_create(button);
    lv_label_set_text(label, svc_mesh_alert_muted(&s_alert_conv)
                             ? M(M_ALERT_ON) : M(M_ALERT_OFF));
    lv_obj_center(label);
}

/* Preserve message line breaks, but keep the list preview to two visual lines.
 * Short previews retain their content height; DOTS marks any hidden tail. */
static lv_obj_t *conv_preview(lv_obj_t *parent, const char *text)
{
    char preview[MESH_TEXT_MAX + 96];
    size_t n = 0;
    for (const char *p = text; *p && n < sizeof preview - 1; p++) {
        /* A CRLF pair is one line break. Keep empty lines and the stored
         * message untouched; only standardise its display line endings. */
        preview[n++] = *p == '\r' ? '\n' : *p;
        if (*p == '\r' && p[1] == '\n') p++;
    }
    preview[n] = '\0';
    lv_obj_t *label = line(parent, preview, 0x8a949e);
    const int32_t spacing = lv_obj_get_style_text_line_space(label, LV_PART_MAIN);
    lv_obj_set_style_max_height(label, 2 * aether_font_26.line_height + spacing,
                               LV_PART_MAIN);
    return label;
}

static void conv_row(lv_obj_t *parent, int index, void *user)
{
    (void)user;
    if (index < 0 || index >= s_conv_n) return;
    const mesh_conv_t *c = &s_conv[index];

    lv_obj_t *card;
    if (c->dm) {
        card = os_swipe_row_create(parent, conv_delete_cb, conv_open_cb,
                                   (void *)(intptr_t)index);
        lv_obj_set_height(card, LV_SIZE_CONTENT);
        lv_obj_set_style_min_height(card, OS_ROW_MIN, LV_PART_MAIN);
        lv_obj_set_style_bg_color(card, lv_color_hex(0x161b22), LV_PART_MAIN);
        lv_obj_set_style_radius(card, 10, LV_PART_MAIN);
        lv_obj_set_style_pad_all(card, 10, LV_PART_MAIN);
        lv_obj_set_style_pad_row(card, 2, LV_PART_MAIN);
        lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(card, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START,
                              LV_FLEX_ALIGN_START);
        lv_obj_set_style_text_font(card, &aether_font_26, LV_PART_MAIN);
    } else {
        card = row_card(parent);
        lv_obj_set_clickable(card, true);
        lv_obj_add_event_cb(card, conv_open_cb, LV_EVENT_CLICKED,
                            (void *)(intptr_t)index);
    }
    lv_obj_add_event_cb(card, conv_long_cb, LV_EVENT_LONG_PRESSED,
                        (void *)(intptr_t)index);

    char title[64];
    conv_title(c, title, sizeof title);

    lv_obj_t *head = lv_obj_create(card);
    lv_obj_set_size(head, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(head, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(head, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(head, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(head, false);
    /* Layout only. Left clickable it counted as a 32 px control of its own on
     * top of the card. */
    lv_obj_set_clickable(head, false);

    lv_obj_t *t = lv_label_create(head);
    lv_label_set_text(t, title);
    lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_max_height(t, aether_font_26.line_height, LV_PART_MAIN);
    lv_obj_set_flex_grow(t, 1);
    lv_obj_set_style_text_color(t, lv_color_hex(c->dm ? 0x9d7cff : 0xe6edf3),
                                LV_PART_MAIN);
    if (svc_mesh_alert_muted(c)) {
        lv_obj_t *muted = line(card, M(M_ALERT_MUTED), 0x8a949e);
        lv_obj_set_style_max_height(muted, aether_font_26.line_height, LV_PART_MAIN);
    }

    const int unread = mesh_msgs_unread(c);
    if (unread > 0) {
        lv_obj_t *b = lv_label_create(head);
        char n[12];
        snprintf(n, sizeof n, "%d", unread);
        lv_label_set_text(b, n);
        lv_obj_set_style_bg_color(b, lv_color_hex(0xe5484d), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_radius(b, 8, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(b, 6, LV_PART_MAIN);
        lv_obj_set_style_text_color(b, lv_color_hex(0xffffff), LV_PART_MAIN);
    }

    const mesh_hist_t *m = last_in(c);
    if (m == NULL) return;

    /* A message is up to MESH_TEXT_MAX, and the prefix is a name or a state, so
     * the buffer has to hold both. The device compiler refuses -- rightly -- to
     * let a preview silently lose its end; the LABEL still elides, which is the
     * right place for that decision. */
    char sub[MESH_TEXT_MAX + 96];
    if (m->from == 0) {
        /* Ours. The state is the thing worth showing, because "sent" alone
         * would be the lie the whole model exists to avoid. */
        /* "Delivered" is a claim about somebody else's radio and only a direct
         * message ever earns it. A broadcast that left the antenna is "sent",
         * which is all anybody can know about one. */
        /* The glyph and the text share a row: the state is a small mark in
         * front of the message, not a word competing with it for the width. */
        lv_obj_t *r = lv_obj_create(card);
        lv_obj_remove_style_all(r);
        lv_obj_set_width(r, LV_PCT(100));
        lv_obj_set_height(r, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(r, 8, LV_PART_MAIN);
        lv_obj_set_scrollable(r, false);
        lv_obj_set_clickable(r, false);
        state_label(r, m);
        snprintf(sub, sizeof sub, "%s", m->text);
        lv_obj_t *tl = conv_preview(r, sub);
        lv_obj_set_flex_grow(tl, 1);
        lv_obj_set_width(tl, 0);
    } else if (c->dm) {
        /* In a direct conversation the sender is the title. Repeating it on the
         * line below is noise — and on a 540 px screen it is noise that pushes
         * the message itself off the end. */
        conv_preview(card, m->text);
    } else {
        /* On a channel the sender is the whole point: several nodes talk and
         * "who said that" is the first question. */
        const mesh_node_t *n = mesh_nodedb_find(m->from);
        char who[48], nm[48];
        snprintf(who, sizeof who, "%s",
                 n ? mesh_nodedb_name(n, nm, sizeof nm) : "");
        if (who[0] == '\0') snprintf(who, sizeof who, "!%08x", (unsigned)m->from);
        snprintf(sub, sizeof sub, "%s: %s", who, m->text);
        conv_preview(card, sub);
    }
}

/* ------------------------------------------------------------- the nodes -- */

static uint32_t s_node;      /* which node the detail view shows */
static bool s_node_whois_asked;
static bool s_map_origin;
static bool node_back(void) { return s_map_origin && app_maps_return(); }
static void return_map_cb(lv_event_t *e) { (void)e; node_back(); }

static void show_node_map_cb(lv_event_t *e)
{
    const uint32_t num = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    const mesh_node_t *n = mesh_nodedb_find(num);
    if (n == NULL || !n->has_pos) return;
    app_maps_focus_mesh_node(num, n->lat / 1e7, n->lon / 1e7);
    os_app_open("maps");
}

static const char *role_name(uint8_t role)
{
    static const char *const names[] = {
        "CLIENT", "CLIENT_MUTE", "ROUTER", "ROUTER_CLIENT", "REPEATER",
        "TRACKER", "SENSOR", "TAK", "CLIENT_HIDDEN", "LOST_AND_FOUND",
        "TAK_TRACKER", "ROUTER_LATE", "CLIENT_BASE"
    };
    return role < sizeof names / sizeof names[0] ? names[role] : NULL;
}

static void kv(lv_obj_t *c, const char *k, const char *v)
{
    lv_obj_t *row = lv_obj_create(c);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(row, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_scrollable(row, false);
    lv_obj_set_clickable(row, false);

    lv_obj_t *a = lv_label_create(row);
    lv_obj_set_width(a, LV_PCT(40));
    lv_label_set_text(a, k);
    lv_obj_set_flex_grow(a, 1);
    lv_obj_set_style_text_color(a, lv_color_hex(0x8a949e), LV_PART_MAIN);

    lv_obj_t *b = lv_label_create(row);
    lv_obj_set_width(b, LV_PCT(57));
    lv_label_set_text(b, v);
    lv_label_set_long_mode(b, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_color(b, lv_color_hex(0xe6edf3), LV_PART_MAIN);
}

static void node_detail_create(lv_obj_t *root);
static void node_layout(lv_event_t *e)
{
    lv_obj_t *root = lv_event_get_target(e);
    if (lv_obj_get_child_count(root) != 2) return;
    lv_obj_t *info = lv_obj_get_child(root, 0), *actions = lv_obj_get_child(root, 1);
    bool wide = lv_obj_get_width(root) > lv_obj_get_height(root);
    lv_obj_set_flex_flow(root, wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_grow(info, wide ? 1 : 0);
    lv_obj_set_width(info, wide ? 0 : LV_PCT(100));
    lv_obj_set_width(actions, wide ? 320 : LV_PCT(100));
}

/* THE WAY INTO A DIRECT MESSAGE, which the app did not have.
 *
 * Conversations, threads and the direct-message warnings were all built, and
 * the only way to reach a direct thread was for somebody to message US first.
 * A node detail is where a person already is when they decide to write to
 * someone, so it is where the button belongs. */
static void node_open(uint32_t num);
static void dm_cb(lv_event_t *e);
static void trace_open_cb(lv_event_t *e);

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
static void react_build(lv_obj_t *root);

static void press_reaction_send_cb(lv_event_t *e)
{
    const char *text = lv_event_get_user_data(e);
    const svc_mesh_tx_t r = svc_mesh_send_text_ref(&s_react_conv, text,
                                                  s_react_msg_id, true);
    if (r == SVC_MESH_TX_OK) { os_view_pop(); return; }
    if (s_react_error) {
        lv_label_set_text(s_react_error, r == SVC_MESH_TX_NO_KEY ? M(M_DM_WAITKEY) :
            r == SVC_MESH_TX_NO_RADIO ? M(M_TX_NORADIO) :
            r == SVC_MESH_TX_NO_CHANNEL ? M(M_TX_NOCHANNEL) :
            r == SVC_MESH_TX_DUTY_SPENT ? M(M_TX_DUTY) : M(M_TX_BUSY));
        lv_obj_set_hidden(s_react_error, false);
        if (s_react_quote && s_react_width > s_react_height)
            lv_obj_set_hidden(s_react_quote, true);
    }
}

static void react_page_cb(lv_event_t *e)
{
    const bool next = (bool)(uintptr_t)lv_event_get_user_data(e);
    if (next && s_react_first + s_react_capacity < aether_emoji_catalog_len)
        s_react_anchor = s_react_first + s_react_capacity;
    else if (!next && s_react_first >= s_react_capacity)
        s_react_anchor = s_react_first - s_react_capacity;
    if (s_react_root) react_build(s_react_root);
}

static lv_obj_t *react_plain(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_clickable(o, false);
    return o;
}

static void react_build(lv_obj_t *root)
{
    s_react_error = s_react_quote = NULL;
    lv_obj_clean(root);
    const bool wide = lv_display_get_horizontal_resolution(NULL) >
                      lv_display_get_vertical_resolution(NULL);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(root, 32, 0);
    lv_obj_set_style_pad_ver(root, wide ? 16 : 32, 0);
    lv_obj_set_style_pad_row(root, 16, 0);
    lv_obj_update_layout(root);
    s_react_width = lv_obj_get_width(root);
    s_react_height = lv_obj_get_height(root);
    const int32_t width = lv_obj_get_content_width(root);
    const int32_t height = lv_obj_get_content_height(root);
    unsigned cols = (width + 16) / (OS_ROW_MIN + 16);
    if (cols > (wide ? 8 : 4)) cols = wide ? 8 : 4;
    if (!cols) cols = 1;
    /* Landscape swaps the quote for a send error, keeping two grid rows on
     * the smaller panel even when the error wraps onto a second line. */
    int rows = (height - 40 - 50 - OS_ROW_MIN - 48 + 16) / (OS_ROW_MIN + 16);
    if (rows > (wide ? 2 : 5)) rows = wide ? 2 : 5;
    if (rows < 1) rows = 1;
    s_react_capacity = cols * (unsigned)rows;
    if (s_react_anchor >= aether_emoji_catalog_len) s_react_anchor = 0;
    s_react_first = s_react_anchor / s_react_capacity * s_react_capacity;

    lv_obj_t *title = lv_label_create(root);
    lv_label_set_text(title, M(M_REACT));
    lv_obj_set_style_text_font(title, &aether_font_32, 0);
    lv_obj_t *quote = s_react_quote = lv_label_create(root);
    lv_obj_set_width(quote, LV_PCT(100));
    lv_label_set_long_mode(quote, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(quote, &aether_font_26, 0);
    lv_obj_set_style_text_color(quote, lv_color_hex(0x9da7b3), 0);
    const mesh_hist_t *msg = mesh_msgs_find(&s_react_conv, s_react_msg_id);
    char name[48];
    const mesh_node_t *node = msg ? mesh_nodedb_find(msg->from) : NULL;
    const char *who = msg && msg->from == 0 ? M(M_YOU) :
        node ? mesh_nodedb_name(node, name, sizeof name) : M(M_ACTIONS);
    lv_label_set_text_fmt(quote, "%s: %s", who, msg ? msg->text : "");

    s_react_error = lv_label_create(root);
    lv_obj_set_width(s_react_error, LV_PCT(100));
    lv_obj_set_style_text_font(s_react_error, &aether_font_20, 0);
    lv_obj_set_style_text_color(s_react_error, lv_color_hex(0xff7b72), 0);
    lv_label_set_text(s_react_error, "");
    lv_obj_set_hidden(s_react_error, true);

    lv_obj_t *grid = react_plain(root);
    lv_obj_set_size(grid, LV_PCT(100), rows * (OS_ROW_MIN + 16) - 16);
    lv_obj_set_style_pad_hor(grid, (width - (int32_t)(cols * (OS_ROW_MIN + 16) - 16)) / 2, 0);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(grid, 16, 0);
    lv_obj_set_style_pad_column(grid, 16, 0);
    for (unsigned i = 0; i < s_react_capacity &&
                         s_react_first + i < aether_emoji_catalog_len; i++) {
        const char *text = aether_emoji_catalog[s_react_first + i];
        lv_obj_t *b = lv_button_create(grid);
        lv_obj_set_size(b, OS_ROW_MIN, OS_ROW_MIN);
        lv_obj_set_style_bg_color(b, lv_color_hex(0x21262d), 0);
        lv_obj_set_style_radius(b, 16, 0);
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
        lv_obj_add_event_cb(b, react_page_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)next);
        if (next ? s_react_first + s_react_capacity >= aether_emoji_catalog_len : !s_react_first)
            lv_obj_add_state(b, LV_STATE_DISABLED);
        lv_obj_t *l = lv_label_create(b);
        lv_obj_set_style_text_font(l, &aether_font_26, 0);
        lv_label_set_text(l, next ? LV_SYMBOL_RIGHT : LV_SYMBOL_LEFT);
        lv_obj_center(l);
    }
}

static void react_resize(lv_event_t *e)
{
    lv_obj_t *root = lv_event_get_target(e);
    if (lv_obj_get_width(root) != s_react_width || lv_obj_get_height(root) != s_react_height)
        react_build(root);
}

static void react_create(lv_obj_t *root)
{
    s_react_root = root;
    react_build(root);
    lv_obj_add_event_cb(root, react_resize, LV_EVENT_SIZE_CHANGED, NULL);
}
static void react_destroy(void) { s_react_root = s_react_error = s_react_quote = NULL; }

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
    if (svc_mesh_can_dm(s_node)) dm_cb(NULL);
}

static void press_options_layout(lv_event_t *e)
{
    lv_obj_t *card = lv_event_get_target(e);
    lv_obj_t *actions = lv_event_get_user_data(e);
    const bool wide = lv_display_get_horizontal_resolution(NULL) >
                      lv_display_get_vertical_resolution(NULL);
    lv_obj_set_style_max_height(card, lv_display_get_vertical_resolution(NULL) - OS_STATUSBAR_H, 0);
    const int32_t width = lv_obj_get_content_width(card);
    lv_obj_set_flex_flow(actions, wide ? LV_FLEX_FLOW_ROW_WRAP : LV_FLEX_FLOW_COLUMN);
    for (uint32_t i = 0; i < lv_obj_get_child_count(actions); i++)
        lv_obj_set_width(lv_obj_get_child(actions, i), wide ? (width - 16) / 2 : width);
}

static void bubble_long_cb(lv_event_t *e)
{
    const uint32_t id = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    const mesh_hist_t *message = mesh_msgs_find(&s_open, id);
    if (!message || message->reaction) return;
    s_press_node = message->from;
    s_press_msg_id = id;

    lv_obj_t *card = os_modal_open(OS_MODAL_SHEET);
    lv_obj_set_style_pad_row(card, 16, 0);
    lv_obj_t *heading = lv_label_create(card);
    lv_label_set_text(heading, M(M_ACTIONS));
    lv_obj_set_width(heading, LV_PCT(100));
    lv_obj_set_style_text_font(heading, &aether_font_32, 0);

    char nm[48], title[64];
    const mesh_node_t *n = mesh_nodedb_find(s_press_node);
    if (s_press_node == 0) snprintf(title, sizeof title, "%s", M(M_YOU));
    else if (n != NULL) snprintf(title, sizeof title, "%s", mesh_nodedb_name(n, nm, sizeof nm));
    else snprintf(title, sizeof title, "!%08x", (unsigned)s_press_node);

    lv_obj_t *h = lv_label_create(card);
    lv_label_set_text(h, title);
    lv_obj_set_style_text_color(h, lv_color_hex(0x9da7b3), LV_PART_MAIN);
    lv_obj_set_style_text_font(h, &aether_font_20, 0);
    lv_obj_set_width(h, LV_PCT(100));
    lv_obj_set_style_align(h, LV_ALIGN_CENTER, LV_PART_MAIN);

    lv_obj_t *actions = react_plain(card);
    lv_obj_set_size(actions, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_row(actions, 16, 0);
    lv_obj_set_style_pad_column(actions, 16, 0);
    const struct { const char *t; lv_event_cb_t cb; uint32_t bg; } ROWS[] = {
        { M(M_REPLY),    press_reply_cb, 0x21262d },
        { M(M_REACT),    press_react_cb, 0x21262d },
        { M(M_NODEINFO), press_info_cb, 0x21262d },
        { M(M_DMTO),     press_dm_cb,   0x21262d },
    };
    for (unsigned i = 0; i < sizeof ROWS / sizeof ROWS[0]; i++) {
        if (i >= 2 && (s_press_node == 0 || s_open.dm)) continue;
        if (i == 3 && !svc_mesh_can_dm(s_press_node)) continue;
        lv_obj_t *b = lv_button_create(actions);
        lv_obj_set_width(b, LV_PCT(100));
        lv_obj_set_height(b, OS_ROW_MIN);
        lv_obj_set_style_bg_color(b, lv_color_hex(ROWS[i].bg), LV_PART_MAIN);
        lv_obj_set_style_radius(b, 10, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(b, ROWS[i].cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *l = lv_label_create(b);
        lv_obj_set_style_text_font(l, &aether_font_26, 0);
        lv_label_set_text(l, ROWS[i].t);
        lv_obj_center(l);
    }
    lv_obj_add_event_cb(card, press_options_layout, LV_EVENT_SIZE_CHANGED, actions);
    lv_obj_update_layout(card);
    lv_obj_send_event(card, LV_EVENT_SIZE_CHANGED, NULL);
}

static void whois_cb(lv_event_t *e)
{
    if (lv_event_get_user_data(e)) s_node = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    lv_obj_t *btn = lv_event_get_target(e);
    lv_obj_t *l = lv_obj_get_child(btn, 0);
    if (svc_mesh_request_nodeinfo(s_node) == SVC_MESH_TX_OK && l != NULL) {
        s_node_whois_asked = true;
        /* Answered on the button, where the eye already is. The name arrives
         * when it arrives -- usually seconds, and the list updates itself. */
        lv_label_set_text(l, M(M_ASKED));
    }
}

static void dm_cb(lv_event_t *e)
{
    if (e && lv_event_get_user_data(e)) s_node = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    const mesh_node_t *n = mesh_nodedb_find(s_node);
    if (n == NULL || !svc_mesh_can_dm(s_node)) return;

    s_open.dm = true;
    s_open.channel = 0;
    s_open.node = s_node;

    static char title[64];
    conv_title(&s_open, title, sizeof title);
    const os_view_t v = {.on_create = thread_create};
    os_view_push(&v);
}

static void fav_cb(lv_event_t *e)
{
    if (lv_event_get_user_data(e)) s_node = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    s_detail_root = lv_obj_get_parent(lv_obj_get_parent(lv_event_get_target(e)));
    const mesh_node_t *n = mesh_nodedb_find(s_node);
    if (n == NULL) return;
    mesh_nodedb_set_favourite(s_node, !n->favourite);
    mesh_nodedb_save();
    /* Rebuilt rather than patched: pinning moves the node in the list behind
     * this view, and a detail screen showing a state its list disagrees with is
     * the kind of thing nobody notices until it matters. */
    if (s_detail_root == NULL) return;
    lv_obj_clean(s_detail_root);
    node_detail_create(s_detail_root);
}

static void node_detail_deleted(lv_event_t *e)
{
    if (s_detail_root == lv_event_get_target(e)) s_detail_root = NULL;
}

static void node_detail_create(lv_obj_t *root)
{
    s_detail_root = root;
    lv_obj_remove_event_cb(root, node_detail_deleted);
    lv_obj_add_event_cb(root, node_detail_deleted, LV_EVENT_DELETE, NULL);
    lv_obj_set_scrollable(root, true);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 8, LV_PART_MAIN);

    const mesh_node_t *n = mesh_nodedb_find(s_node);
    if (n == NULL) { empty(root, M(M_NONODES), M(M_QUIET)); return; }

    lv_obj_t *c = row_card(root);
    lv_obj_update_layout(root);
    lv_obj_set_clickable(c, false);
    bool wide = lv_obj_get_width(root) > lv_obj_get_height(root);
    lv_obj_set_flex_flow(root, wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    if (wide) { lv_obj_set_width(c, 0); lv_obj_set_flex_grow(c, 1); }
    lv_obj_t *actions = lv_obj_create(root);
    lv_obj_remove_style_all(actions);
    lv_obj_set_clickable(actions, false);
    lv_obj_set_scrollable(actions, false);
    lv_obj_set_size(actions, wide ? 320 : LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(actions, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(actions, OS_TOUCH_GAP, 0);
    bool returning_to_map = s_map_origin && os_view_depth() == 2 && app_maps_has_return();
    if (returning_to_map) {
        lv_obj_t *back = lv_button_create(actions);
        lv_obj_set_size(back, LV_PCT(100), OS_ROW_MIN);
        lv_obj_add_event_cb(back, return_map_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *label = lv_label_create(back);
        lv_label_set_text(label, M(M_RETURN_MAP)); lv_obj_center(label);
    }

    char v[80], id[16];
    snprintf(id, sizeof id, "!%08x", (unsigned)n->num);
    /* BOTH NAMES, AND UNDER THEIR OWN LABELS.
     *
     * The long name was never shown at all, and the short one was drawn under
     * M_APP -- which is the string "Meshtastic". A node called ADAN appeared as
     * "Meshtastic: ADAN". Both names travel over the air and both are what
     * somebody reads against another device's screen, so both get a row.
     *
     * A node that has not introduced itself can still be queried with the
     * action below; unknown names do not need placeholder rows. */
    if (n->long_name[0])  kv(c, M(M_LONGNAME), n->long_name);
    if (n->short_name[0]) kv(c, M(M_SHORTNAME), n->short_name);
    kv(c, "ID", id);
    if (n->hw_model[0]) {
        char *end;
        unsigned long long id = strtoull(n->hw_model, &end, 10);
        const char *model = *end == '\0' && id <= UINT32_MAX
            ? mesh_hw_model_name((uint32_t)id) : NULL;
        kv(c, "Hardware", model ? model : n->hw_model);
    }
    /* A User that omitted proto3's zero-valued role is CLIENT. A node learned
     * only from a packet header has no User yet, so its role stays unknown. */
    if (n->has_role && role_name(n->role)) kv(c, M(M_ROLE), role_name(n->role));
    else if (!n->has_role && (n->long_name[0] || n->short_name[0]))
        kv(c, M(M_ROLE), "CLIENT");

    char hops[32];
    hops_text(hops, sizeof hops, n->hops);
    if (n->hops >= 0) kv(c, M(M_HOPS_LBL), hops);

    /* The SNR only when we have one. It is not stored in the node file, so a
     * reloaded node has 0.0 — and printing "SNR 0.0" claims a measurement
     * nobody made. A missing number said missing beats a plausible zero. */
    if (n->snr_db != 0.0f) {
        snprintf(v, sizeof v, "%d dBm · SNR %.1f", n->rssi_dbm, (double)n->snr_db);
    } else {
        if (n->rssi_dbm) snprintf(v, sizeof v, "%d dBm", n->rssi_dbm);
        else snprintf(v, sizeof v, "—");
    }
    if (n->rssi_dbm || n->snr_db != 0.0f) kv(c, M(M_SIGNAL), v);

    if (n->has_pos) {
        snprintf(v, sizeof v, "%.4f %.4f", n->lat / 1e7, n->lon / 1e7);
        kv(c, M(M_POS), v);
        /* How far and which way, from our own fix -- when there is one, and
         * not for ourselves, where the answer is "here". */
        char rel[80];
        if (n->num != s_cfg.node_num && svc_mesh_fmt_relative(rel, sizeof rel, n->lat, n->lon))
            kv(c, M(M_WP_DISTANCE), rel);
    }

    if (n->has_battery) {
        if (n->battery_pct > 100) kv(c, M(M_BATT), M(M_EXTERNAL_POWER));
        else {
            snprintf(v, sizeof v, "%u %%", n->battery_pct);
            kv(c, M(M_BATT), v);
        }
    }
    if (n->has_voltage) {
        snprintf(v, sizeof v, "%.2f V", (double)n->voltage);
        kv(c, M(M_VOLTAGE), v);
    }
    if (n->has_channel_utilization) {
        snprintf(v, sizeof v, "%.1f %%", (double)n->channel_utilization);
        kv(c, M(M_CHANNEL_UTIL), v);
    }
    if (n->has_air_util_tx) {
        snprintf(v, sizeof v, "%.2f %%", (double)n->air_util_tx);
        kv(c, M(M_AIR_UTIL_TX), v);
    }

    char seen[16];
    ago(seen, sizeof seen, n->last_heard_s, now_s());
    if (n->last_heard_s) kv(c, M(M_SEEN), seen);

    /* Only worth offering when we do not already know. One transmission for a
     * name, against hours of waiting for their own periodic broadcast. */
    if (n->long_name[0] == '\0' && n->short_name[0] == '\0') {
        lv_obj_t *wb = lv_button_create(actions);
        lv_obj_set_width(wb, LV_PCT(100));
        lv_obj_set_height(wb, OS_ROW_MIN);
        lv_obj_set_style_bg_color(wb, lv_color_hex(0x1f3b63), LV_PART_MAIN);
        lv_obj_set_style_radius(wb, 10, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(wb, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(wb, whois_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)n->num);
        lv_obj_t *wl = lv_label_create(wb);
        lv_label_set_text(wl, M(s_node_whois_asked ? M_ASKED : M_WHOIS));
        lv_obj_center(wl);
    }

    /* Message first: writing to somebody is what a node detail is usually
     * opened for, and pinning is the housekeeping beside it. */
    if (n->has_pos && !returning_to_map) {
        lv_obj_t *map = lv_button_create(actions);
        lv_obj_set_size(map, LV_PCT(100), OS_ROW_MIN);
        lv_obj_set_style_bg_color(map, lv_color_hex(0x1f3b63), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(map, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(map, show_node_map_cb, LV_EVENT_CLICKED,
                            (void *)(uintptr_t)n->num);
        lv_obj_t *label = lv_label_create(map);
        lv_label_set_text(label, M(M_SHOW_MAP));
        lv_obj_center(label);
    }

    if (svc_mesh_can_dm(n->num)) {
        lv_obj_t *mb = lv_button_create(actions);
        lv_obj_set_width(mb, LV_PCT(100));
        lv_obj_set_height(mb, OS_ROW_MIN);
        lv_obj_set_style_bg_color(mb, lv_color_hex(0x1f6feb), LV_PART_MAIN);
        lv_obj_set_style_radius(mb, 10, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(mb, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(mb, dm_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)n->num);
        lv_obj_t *ml = lv_label_create(mb);
        lv_label_set_text(ml, M(M_MESSAGE));
        lv_obj_center(ml);
    }

    if (n->num != s_cfg.node_num) {
        lv_obj_t *tb = lv_button_create(actions);
        lv_obj_set_size(tb, LV_PCT(100), OS_ROW_MIN);
        lv_obj_set_style_bg_color(tb, lv_color_hex(0x1f3b63), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(tb, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(tb, trace_open_cb, LV_EVENT_CLICKED,
                            (void *)(uintptr_t)n->num);
        lv_obj_t *tl = lv_label_create(tb);
        lv_label_set_text(tl, M(M_TRACE_ACTION));
        lv_obj_center(tl);
    }

    lv_obj_t *b = lv_button_create(actions);
    lv_obj_set_height(b, OS_ROW_MIN);
    lv_obj_set_width(b, LV_PCT(100));
    lv_obj_set_style_bg_color(b, lv_color_hex(n->favourite ? 0x6e3b58 : 0x30363d),
                              LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(b, fav_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)n->num);
    lv_obj_t *bl = lv_image_create(b);
    lv_image_set_src(bl, n->favourite ? &mesh_heart_filled : &mesh_heart_outline);
    lv_obj_center(bl);

    lv_obj_remove_event_cb(root, node_layout);
    lv_obj_add_event_cb(root, node_layout, LV_EVENT_SIZE_CHANGED, NULL);
}

/* A traceroute belongs to the node the user opened, not to whichever node
 * the list happens to select while the radio is waiting. The service keeps
 * the packet id and result; this view only snapshots and draws them. */
static lv_obj_t *s_trace_root;
static lv_timer_t *s_trace_timer;
static lv_obj_t *s_trace_countdown;
static bool s_trace_wake_held;
static uint32_t s_trace_seen_rev;
static uint32_t s_trace_seen_nodes_rev;
static uint32_t s_trace_target;
static svc_mesh_tx_t s_trace_send_error;

static void trace_wake_sync(const svc_mesh_trace_t *snap)
{
    const bool waiting = s_trace_root && s_trace_send_error == SVC_MESH_TX_OK &&
        snap->target == s_trace_target &&
        (snap->state == SVC_MESH_TRACE_QUEUED ||
         snap->state == SVC_MESH_TRACE_WAITING);
    if (waiting && !s_trace_wake_held) {
        os_power_wake_lock();
        s_trace_wake_held = true;
    } else if (!waiting && s_trace_wake_held) {
        os_power_wake_unlock();
        s_trace_wake_held = false;
    }
}

static const char *trace_name(uint32_t num, char *buf, size_t cap)
{
    if (num == MESH_NODE_BROADCAST || num == 0) return M(M_TRACE_UNKNOWN);
    const mesh_node_t *n = mesh_nodedb_find(num);
    if (n) return mesh_nodedb_name(n, buf, cap);
    snprintf(buf, cap, "!%08x", (unsigned)num);
    return buf;
}

static void trace_hop(lv_obj_t *row, uint32_t num, const char *role,
                      bool has_snr, int32_t snr_q4, bool destination)
{
    lv_obj_t *card = lv_obj_create(row);
    lv_obj_set_size(card, 173, 128);
    lv_obj_set_style_bg_color(card, lv_color_hex(destination ? 0x14251e : 0x161b22), 0);
    lv_obj_set_style_border_color(card, lv_color_hex(destination ? 0x238636 : 0x30363d), 0);
    lv_obj_set_style_radius(card, 12, 0);
    lv_obj_set_style_pad_all(card, 10, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(card, 4, 0);
    lv_obj_set_scrollable(card, false);
    char fallback[48];
    lv_obj_t *name = line(card, trace_name(num, fallback, sizeof fallback), 0xe6edf3);
    lv_obj_set_style_text_font(name, &aether_font_20, 0);
    lv_obj_t *sub = line(card, role, 0x8b949e);
    lv_obj_set_style_text_font(sub, &aether_font_20, 0);
    if (has_snr && snr_q4 != -128) {
        char db[32];
        snprintf(db, sizeof db, "SNR %.1f dB", snr_q4 / 4.0);
        lv_obj_t *sn = line(card, db, 0x58a6ff);
        lv_obj_set_style_text_font(sn, &aether_font_20, 0);
    }
}

static const char *trace_tx_error(svc_mesh_tx_t e)
{
    switch (e) {
        case SVC_MESH_TX_NO_RADIO: return M(M_TX_NORADIO);
        case SVC_MESH_TX_NO_CHANNEL: return M(M_TX_NOCHANNEL);
        case SVC_MESH_TX_DUTY_SPENT: return M(M_TX_DUTY);
        case SVC_MESH_TX_BUSY: return M(M_TX_BUSY);
        default: return M(M_TRACE_FAILED);
    }
}

static void trace_redraw(void);
static void trace_retry_cb(lv_event_t *e)
{
    (void)e;
    s_trace_send_error = svc_mesh_trace_start(s_trace_target);
    trace_redraw();
}

static void trace_redraw(void)
{
    if (!s_trace_root) return;
    svc_mesh_trace_t snap;
    svc_mesh_trace_snapshot(&snap);
    trace_wake_sync(&snap);
    s_trace_seen_rev = snap.revision;
    s_trace_seen_nodes_rev = mesh_nodedb_revision();
    lv_obj_t *root = s_trace_root;
    s_trace_countdown = NULL;
    lv_obj_clean(root);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 10, 0);
    lv_obj_set_style_pad_row(root, 8, 0);
    lv_obj_set_scrollable(root, true);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);

    char fallback[48], title[96];
    snprintf(title, sizeof title, "%s · %s", M(M_TRACE_TITLE),
             trace_name(s_trace_target, fallback, sizeof fallback));
    lv_obj_t *heading = line(root, title, 0xe6edf3);
    lv_obj_set_style_text_font(heading, &aether_font_26, 0);

    const char *status = M(M_TRACE_WAITING);
    uint32_t status_color = 0x1f3b63;
    if (s_trace_send_error != SVC_MESH_TX_OK) {
        status = trace_tx_error(s_trace_send_error); status_color = 0x6e3b27;
    } else if (snap.target != s_trace_target) {
        status = M(M_TRACE_FAILED); status_color = 0x6e3b27;
    } else {
        switch (snap.state) {
            case SVC_MESH_TRACE_QUEUED: status = M(M_TRACE_QUEUED); break;
            case SVC_MESH_TRACE_WAITING: status = M(M_TRACE_WAITING); break;
            case SVC_MESH_TRACE_RECEIVED:
                status = M(M_TRACE_RECEIVED); status_color = 0x14251e; break;
            case SVC_MESH_TRACE_TIMEOUT:
                status = M(M_TRACE_TIMEOUT); status_color = 0x6e3b27; break;
            case SVC_MESH_TRACE_FAILED:
                status = M(M_TRACE_FAILED); status_color = 0x6e3b27; break;
            default: status = M(M_TRACE_FAILED); status_color = 0x6e3b27; break;
        }
    }
    lv_obj_t *banner = lv_obj_create(root);
    lv_obj_set_size(banner, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(banner, 54, 0);
    lv_obj_set_style_bg_color(banner, lv_color_hex(status_color), 0);
    lv_obj_set_style_border_width(banner, 0, 0);
    lv_obj_set_style_radius(banner, 12, 0);
    lv_obj_set_flex_flow(banner, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(banner, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(banner, 8, 0);
    lv_obj_set_scrollable(banner, false);
    char status_detail[100];
    if (snap.state == SVC_MESH_TRACE_FAILED && snap.routing_error &&
        s_trace_send_error == SVC_MESH_TX_OK) {
        snprintf(status_detail, sizeof status_detail, "%s (%u)", status,
                 (unsigned)snap.routing_error);
        status = status_detail;
    }
    lv_obj_t *st = line(banner, status, 0xe6edf3);
    lv_obj_set_style_text_font(st, &aether_font_20, 0);
    lv_obj_set_width(st, 0);
    lv_obj_set_flex_grow(st, 1);
    lv_label_set_long_mode(st, LV_LABEL_LONG_MODE_WRAP);
    if (s_trace_send_error == SVC_MESH_TX_OK && snap.target == s_trace_target &&
        (snap.state == SVC_MESH_TRACE_QUEUED ||
         snap.state == SVC_MESH_TRACE_WAITING)) {
        lv_obj_t *spin = lv_spinner_create(banner);
        lv_obj_set_size(spin, 24, 24);
        lv_spinner_set_anim_params(spin, 900, 200);
        s_trace_countdown = line(banner, "", 0x8b949e);
        lv_obj_set_width(s_trace_countdown, 72);
        lv_label_set_long_mode(s_trace_countdown, LV_LABEL_LONG_MODE_CLIP);
        if (snap.state == SVC_MESH_TRACE_WAITING)
            lv_label_set_text_fmt(s_trace_countdown, "%u s", (unsigned)snap.seconds_remaining);
    }

    if (s_trace_send_error == SVC_MESH_TX_OK &&
        snap.target == s_trace_target && snap.state == SVC_MESH_TRACE_RECEIVED) {
        lv_obj_t *path = lv_obj_create(root);
        lv_obj_set_size(path, LV_PCT(100), 155);
        lv_obj_set_style_bg_opa(path, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(path, 0, 0);
        lv_obj_set_style_pad_all(path, 0, 0);
        lv_obj_set_style_pad_column(path, 8, 0);
        lv_obj_set_flex_flow(path, LV_FLEX_FLOW_ROW);
        lv_obj_set_scroll_dir(path, LV_DIR_HOR);
        trace_hop(path, s_cfg.node_num, M(M_TRACE_ORIGIN), false, 0, false);
        for (uint8_t i = 0; i < snap.route.route_count; i++) {
            char role[24];
            snprintf(role, sizeof role, "%s %u", M(M_HOP), (unsigned)(i + 1));
            trace_hop(path, snap.route.route[i], role,
                      i < snap.route.snr_towards_count,
                      snap.route.snr_towards[i], false);
        }
        trace_hop(path, s_trace_target, M(M_TRACE_DEST),
                  snap.route.snr_towards_count > snap.route.route_count,
                  snap.route.snr_towards_count > snap.route.route_count ?
                    snap.route.snr_towards[snap.route.route_count] : 0, true);

        lv_obj_t *back = row_card(root);
        line(back, M(M_TRACE_RETURN), 0xe6edf3);
        if (snap.route.route_back_count == 0 && snap.return_hops != 0) {
            line(back, M(M_TRACE_RETURN_UNKNOWN), 0x8b949e);
        } else {
            char route_text[350] = "";
            char namebuf[48];
            snprintf(route_text, sizeof route_text, "%s", trace_name(s_trace_target, namebuf, sizeof namebuf));
            for (uint8_t i = 0; i < snap.route.route_back_count; i++) {
                char part[64];
                snprintf(part, sizeof part, "  ›  %s",
                         trace_name(snap.route.route_back[i], namebuf, sizeof namebuf));
                strncat(route_text, part, sizeof route_text - strlen(route_text) - 1);
            }
            strncat(route_text, "  ›  ", sizeof route_text - strlen(route_text) - 1);
            strncat(route_text, M(M_TRACE_ORIGIN), sizeof route_text - strlen(route_text) - 1);
            lv_obj_t *path_text = line(back, route_text, 0x8b949e);
            lv_label_set_long_mode(path_text, LV_LABEL_LONG_MODE_WRAP);
        }
    }

    lv_obj_t *retry = lv_button_create(root);
    lv_obj_set_size(retry, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_bg_color(retry, lv_color_hex(0x1f6feb), 0);
    lv_obj_add_event_cb(retry, trace_retry_cb, LV_EVENT_CLICKED, NULL);
    if (s_trace_send_error == SVC_MESH_TX_OK && snap.target == s_trace_target &&
        (snap.state == SVC_MESH_TRACE_QUEUED ||
         snap.state == SVC_MESH_TRACE_WAITING))
        lv_obj_add_state(retry, LV_STATE_DISABLED);
    lv_obj_t *rl = lv_label_create(retry);
    lv_label_set_text(rl, M(M_TRACE_RETRY));
    lv_obj_center(rl);
}

static void trace_tick(lv_timer_t *t)
{
    (void)t;
    svc_mesh_trace_t snap;
    svc_mesh_trace_snapshot(&snap);
    trace_wake_sync(&snap);
    if (s_trace_root &&
        (snap.revision != s_trace_seen_rev ||
         mesh_nodedb_revision() != s_trace_seen_nodes_rev))
        trace_redraw();
    else if (s_trace_countdown && snap.state == SVC_MESH_TRACE_WAITING &&
             snap.target == s_trace_target)
        lv_label_set_text_fmt(s_trace_countdown, "%u s", (unsigned)snap.seconds_remaining);
}

static void trace_view_deleted(lv_event_t *e)
{
    (void)e;
    if (s_trace_timer) { lv_timer_delete(s_trace_timer); s_trace_timer = NULL; }
    if (s_trace_wake_held) { os_power_wake_unlock(); s_trace_wake_held = false; }
    s_trace_countdown = NULL;
    s_trace_root = NULL;
}

static void trace_view_create(lv_obj_t *root)
{
    s_trace_root = root;
    lv_obj_add_event_cb(root, trace_view_deleted, LV_EVENT_DELETE, NULL);
    trace_redraw();
    s_trace_timer = lv_timer_create(trace_tick, 700, NULL);
}

static void trace_open_cb(lv_event_t *e)
{
    s_trace_target = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    s_trace_send_error = svc_mesh_trace_start(s_trace_target);
    const os_view_t v = {.on_create = trace_view_create};
    os_view_push(&v);
}

/* Pushing a node detail, in one place. The row, the map's card and a long
 * press on a message all want the same thing. */
static void node_open(uint32_t num)
{
    const mesh_node_t *n = mesh_nodedb_find(num);
    if (n == NULL) return;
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
    if (os_list_click_blocked(s_list, e)) return;
    const int index = (int)(intptr_t)lv_event_get_user_data(e);
    const mesh_node_t *n = mesh_nodedb_at(index);
    if (n != NULL) node_open(n->num);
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
typedef enum { SORT_RECENT = 0, SORT_NAME, SORT_HOPS, SORT_SIGNAL, SORT_COUNT } node_sort_t;

/* A FILTER, not a fifth sort, and it lives on its own chip for that reason.
 * Favourites already sort to the top; this is for when the list is long enough
 * that "the top" is still two hundred nodes away from the ones that matter. */
static bool s_fav_only;

static node_sort_t s_sort;
static char        s_search[24];
EXT_RAM_BSS_ATTR static uint16_t    s_idx[MESH_NODES_MAX];
static int         s_idx_n;

/* Case-insensitive substring, ASCII. Node names are Latin here and a full
 * Unicode fold would be a lot of table for a search box. */
static bool contains_ci(const char *hay, const char *needle)
{
    if (needle[0] == '\0') return true;
    const size_t nl = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nl && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == nl) return true;
    }
    return false;
}

static int cmp_nodes(const void *a, const void *b)
{
    const mesh_node_t *x = mesh_nodedb_at(*(const uint16_t *)a);
    const mesh_node_t *y = mesh_nodedb_at(*(const uint16_t *)b);
    if (x == NULL || y == NULL) return 0;

    char xb[48], yb[48];
    switch (s_sort) {
    case SORT_NAME:
        return strcasecmp(mesh_nodedb_name(x, xb, sizeof xb),
                          mesh_nodedb_name(y, yb, sizeof yb));
    case SORT_HOPS: {
        /* Unknown sorts last, not first: -1 would otherwise put every node that
         * never told us its hop start at the top of a list about nearness. */
        const int hx = x->hops < 0 ? 99 : x->hops;
        const int hy = y->hops < 0 ? 99 : y->hops;
        if (hx != hy) return hx - hy;
        break;
    }
    case SORT_SIGNAL:
        if (x->rssi_dbm != y->rssi_dbm) return y->rssi_dbm - x->rssi_dbm;
        break;
    default:
        break;
    }
    /* Ties, and SORT_RECENT itself: newest first. */
    if (x->last_heard_s != y->last_heard_s)
        return (y->last_heard_s > x->last_heard_s) ? 1 : -1;
    return 0;
}

static void rebuild_index(void)
{
    s_idx_n = 0;
    const int n = mesh_nodedb_count();
    for (int i = 0; i < n && i < MESH_NODES_MAX; i++) {
        const mesh_node_t *nd = mesh_nodedb_at(i);
        if (nd == NULL) continue;
        if (nd->num == s_cfg.node_num) continue;
        if (s_fav_only && !nd->favourite) continue;
        if (s_search[0] != '\0') {
            char nm[48], id[16];
            snprintf(id, sizeof id, "!%08x", (unsigned)nd->num);
            if (!contains_ci(mesh_nodedb_name(nd, nm, sizeof nm), s_search) &&
                !contains_ci(id, s_search) &&
                !contains_ci(nd->short_name, s_search)) continue;
        }
        s_idx[s_idx_n++] = (uint16_t)i;
    }
    if (s_idx_n > 1) qsort(s_idx, (size_t)s_idx_n, sizeof s_idx[0], cmp_nodes);
}

static void node_row(lv_obj_t *parent, int index, void *user)
{
    (void)user;
    if (index < 0 || index >= s_idx_n) return;
    const int real = s_idx[index];
    const mesh_node_t *n = mesh_nodedb_at(real);
    if (n == NULL) return;

    lv_obj_t *card = row_card(parent);
    lv_obj_set_height(card, 144);
    lv_obj_set_clickable(card, true);
    lv_obj_add_event_cb(card, node_open_cb, LV_EVENT_CLICKED, (void *)(intptr_t)real);

    char nm[48], name[64];
    snprintf(name, sizeof name, "%s%s",
             n->favourite ? "* " : "", mesh_nodedb_name(n, nm, sizeof nm));
    line(card, name, n->favourite ? 0xd29922 : 0xe6edf3);

    /* Wide enough for the worst case the compiler can prove: an rssi is at most
     * four characters but snprintf cannot know that, and -Werror=format-truncation
     * is right to insist rather than let a node's line silently lose its end. */
    char hops[32], seen[16], sub[160];
    hops_text(hops, sizeof hops, n->hops);
    ago(seen, sizeof seen, n->last_heard_s, now_s());
    if (n->long_name[0] == '\0' && n->short_name[0] == '\0') {
        snprintf(sub, sizeof sub, "%s · %s · %s", hops, seen, M(M_NEVER));
    } else {
        snprintf(sub, sizeof sub, "%s · %s · %d dBm", hops, seen, n->rssi_dbm);
    }
    line(card, sub, 0x8a949e);

    /* THE THIRD IDENTITY, so this list can be read against another device.
     * Meshtastic shows a short name on a map and an "!id" in its node list, and
     * somebody comparing two screens needs whichever one the other screen is
     * using. Only drawn when the name above is not already the id. */
    if (n->long_name[0] != '\0' || n->short_name[0] != '\0') {
        char ident[40];
        if (n->short_name[0] != '\0') {
            snprintf(ident, sizeof ident, "%s · !%08x", n->short_name, (unsigned)n->num);
        } else {
            snprintf(ident, sizeof ident, "!%08x", (unsigned)n->num);
        }
        line(card, ident, 0x6e7681);
    }
}

/* ================================================================ waypoints */

static uint32_t   s_wp;                 /* the waypoint the detail view shows */
static bool       s_wp_map_origin;      /* opened from the map's card: Back returns there */
static lv_obj_t  *s_wp_detail_root;
static lv_obj_t  *s_wp_err;
static uint32_t   s_seen_wps_rev;

static bool wp_back(void) { return s_wp_map_origin && app_maps_return(); }
static void wp_return_map_cb(lv_event_t *e) { (void)e; wp_back(); }

static void wp_show_map(uint32_t id)
{
    const mesh_wp_t *w = mesh_wps_find(id);
    if (w == NULL) return;
    app_maps_focus_waypoint(id, w->lat / 1e7, w->lon / 1e7);
    os_app_open("maps");
}

static void wp_map_cb(lv_event_t *e) { (void)e; wp_show_map(s_wp); }

/* A grey key and a coloured value: the state of one of OUR pins wants colour. */
static void kv_col(lv_obj_t *c, const char *k, const char *v, uint32_t colour)
{
    kv(c, k, v);
    lv_obj_t *row = lv_obj_get_child(c, -1);
    lv_obj_t *val = lv_obj_get_child(row, 1);
    lv_obj_set_style_text_color(val, lv_color_hex(colour), LV_PART_MAIN);
}

static lv_obj_t *big_button(lv_obj_t *parent, const char *text, uint32_t bg, uint32_t fg,
                            lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_radius(b, 10, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(fg), LV_PART_MAIN);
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
    if (wp_back()) return;
    os_view_pop();
}

static void wp_del_me_cb(lv_event_t *e)  { (void)e; wp_delete_do(false); }
static void wp_del_all_cb(lv_event_t *e) { (void)e; wp_delete_do(true); }
static void wp_del_cancel_cb(lv_event_t *e) { (void)e; os_modal_close(); }

static void wp_delete_cb(lv_event_t *e)
{
    (void)e;
    const mesh_wp_t *w = mesh_wps_find(s_wp);
    if (w == NULL) return;
    char title[96], ch[48], sub[300], who[64];
    lv_obj_t *card = os_modal_open(OS_MODAL_SHEET);
    snprintf(title, sizeof title, M(M_WP_DEL_TITLE), w->name);
    lv_obj_t *h = lv_label_create(card);
    lv_label_set_text(h, title);
    lv_label_set_long_mode(h, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(h, LV_PCT(100));
    lv_obj_set_style_text_font(h, &aether_font_32, LV_PART_MAIN);

    big_button(card, M(M_WP_DEL_ME), 0x30363d, 0xe6edf3, wp_del_me_cb, NULL);
    modal_caption(card, M(M_WP_DEL_ME_SUB));

    const bool can = mesh_wp_can_modify(w, s_cfg.node_num);
    lv_obj_t *all = big_button(card, M(M_WP_DEL_ALL), can ? 0x8b2c31 : 0x30363d,
                               can ? 0xffffff : 0x6e7681, can ? wp_del_all_cb : NULL, NULL);
    if (!can) lv_obj_add_state(all, LV_STATE_DISABLED);
    chan_name(w->channel, ch, sizeof ch);
    if (can) snprintf(sub, sizeof sub, M(M_WP_DEL_ALL_SUB), ch);
    else snprintf(sub, sizeof sub, M(M_WP_DEL_LOCKED), node_label(w->locked_to, who, sizeof who));
    modal_caption(card, sub);
    big_button(card, M(M_WP_CANCEL), 0x0d1117, 0xe6edf3, wp_del_cancel_cb, NULL);
}

/* ---- the editor ---------------------------------------------------------- */

/* Why a private send was refused, in words. */
static const char *wp_direct_error(svc_mesh_tx_t r)
{
    switch (r) {
    case SVC_MESH_TX_NO_SUCH: return M(M_WP_ERR_GONE);
    case SVC_MESH_TX_NO_CHAT: return M(M_WP_ERR_NOCHAT);
    case SVC_MESH_TX_NO_KEY:  return M(M_DM_WAITKEY);
    default:                  return wp_tx_error(r);
    }
}

static mesh_wp_t  s_e;                  /* the working copy */
static bool       s_e_new;
static int        s_e_exp;              /* 0..3 = 1h 8h 24h 7d, 4 = never, -1 = as it was */
static bool       s_e_map_origin;
static uint32_t   s_e_dm;               /* 0 = a channel, else the node it goes to privately */
static lv_obj_t  *s_e_lock_row;
static lv_obj_t  *s_e_root, *s_e_name, *s_e_desc, *s_e_name_cnt, *s_e_desc_cnt;
static lv_obj_t  *s_e_icon_img, *s_e_icon_btn, *s_e_chan_lbl, *s_e_priv, *s_e_err;
static lv_obj_t  *s_e_send_lbl, *s_e_lock_sw, *s_e_chip[5], *s_e_exp_note;

static const uint32_t EXP_SECS[4] = {3600u, 28800u, 86400u, 604800u};
static const char *const EXP_LBL[4] = {"1 h", "8 h", "24 h", "7 d"};

static bool e_back(void) { return s_e_map_origin && app_maps_return(); }

static void e_counters(void)
{
    char b[24];
    if (s_e_name_cnt) {
        snprintf(b, sizeof b, "%u/%u", (unsigned)strlen(lv_textarea_get_text(s_e_name)), MESH_WP_NAME_MAX - 1);
        lv_label_set_text(s_e_name_cnt, b);
    }
    if (s_e_desc_cnt) {
        snprintf(b, sizeof b, "%u/%u", (unsigned)strlen(lv_textarea_get_text(s_e_desc)), MESH_WP_DESC_MAX - 1);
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
        while (n && ((unsigned char)t[n] & 0xC0u) == 0x80u) n--;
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
    char ch[80], text[360], who[64];
    if (s_e_dm) {
        node_label(s_e_dm, who, sizeof who);
        snprintf(ch, sizeof ch, "%s \xC2\xB7 %s", who, M(M_DIRECTS));
    } else {
        chan_name(s_e.channel, ch, sizeof ch);
    }
    if (s_e_chan_lbl) lv_label_set_text(s_e_chan_lbl, ch);
    if (s_e_send_lbl) {
        /* Editing SAVES: the destination was chosen when it was created. */
        if (!s_e_new) snprintf(text, sizeof text, "%s", M(M_WP_SAVE));
        else snprintf(text, sizeof text, s_e_dm ? M(M_WP_SEND_TO) : M(M_WP_SEND), s_e_dm ? who : ch);
        lv_label_set_text(s_e_send_lbl, text);
    }
    /* A lock is about who may change a pin later, which only means something for
     * one out on a channel. */
    if (s_e_lock_row) lv_obj_set_hidden(s_e_lock_row, s_e_dm != 0);
    if (s_e_priv) {
        if (s_e_dm) {
            snprintf(text, sizeof text, M(M_WP_PRIVACY_DM), who);
        } else {
            snprintf(text, sizeof text, M(M_WP_PRIVACY), ch);
            if (s_cfg.position_enabled && s_cfg.position_precision > MESH_POS_PRECISION_OFF &&
                s_cfg.position_precision < MESH_POS_PRECISION_EXACT) {
                char coarse[24], second[160];
                svc_mesh_fmt_distance(coarse, sizeof coarse,
                                      (uint32_t)(mesh_position_bucket_cm(s_cfg.position_precision) / 100u));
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
        if (!s_e_chip[i]) continue;
        const bool on = (i == s_e_exp);
        const bool usable = clock || i == 4;
        lv_obj_set_style_bg_color(s_e_chip[i], lv_color_hex(on ? 0x1f6feb : 0x21262d), LV_PART_MAIN);
        lv_obj_set_style_opa(s_e_chip[i], usable ? LV_OPA_COVER : LV_OPA_40, LV_PART_MAIN);
    }
    if (s_e_exp_note) {
        char t[96] = "";
        if (!clock) snprintf(t, sizeof t, "%s", M(M_WP_NOCLOCK));
        else if (s_e_exp < 0) {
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
    if (i != 4 && !mesh_wp_clock_ok(now_s())) return;   /* a duration needs a clock */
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
            if (!emoji_image(cp, true)) continue;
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
    s_e_dm = 0;
    os_modal_close();
    e_sync();
}

static void e_dm_pick_cb(lv_event_t *e)
{
    s_e_dm = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    os_modal_close();
    e_sync();
}

/* WHERE IT GOES: a channel, or -- for a NEW pin -- one of the direct chats that
 * already exist. A private pin never touches a channel. An existing pin stays on
 * channels: its copy out there would otherwise be left saying something the
 * local one no longer does. */
static void e_chan_cb(lv_event_t *e)
{
    (void)e;
    /* Editing resends to where it went the first time: there is nothing to pick. */
    if (!s_e_new) return;
    int enabled = 0;
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) if (s_cfg.channels[i].enabled) enabled++;
    uint32_t nodes[SHARE_CHATS_MAX], last[SHARE_CHATS_MAX];
    const int chats = s_e_new ? direct_chats(nodes, last, SHARE_CHATS_MAX) : 0;
    if (enabled + chats <= 1) return;         /* nothing to choose between */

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

    if (enabled > 0) modal_caption(list, M(M_CHANNELS));
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++) {
        if (!s_cfg.channels[i].enabled) continue;
        char ch[48];
        chan_name((uint8_t)i, ch, sizeof ch);
        big_button(list, ch, (!s_e_dm && i == s_e.channel) ? 0x1f6feb : 0x21262d, 0xe6edf3,
                   e_chan_pick_cb, (void *)(uintptr_t)i);
    }
    if (chats > 0) modal_caption(list, M(M_DIRECTS));
    for (int i = 0; i < chats; i++) {
        char who[64], age[40], sub[100];
        node_label(nodes[i], who, sizeof who);
        const uint32_t now = now_s();
        age[0] = '\0';
        if (last[i] && now >= last[i]) svc_mesh_fmt_age(age, sizeof age, now - last[i]);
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
    snprintf(w.name, sizeof w.name, "%s", name);
    snprintf(w.desc, sizeof w.desc, "%s", lv_textarea_get_text(s_e_desc));
    const uint32_t now = now_s();
    if (s_e_exp >= 0 && s_e_exp < 4) w.expire_s = now + EXP_SECS[s_e_exp];
    else if (s_e_exp == 4) w.expire_s = 0;
    w.locked_to = lv_obj_has_state(s_e_lock_sw, LV_STATE_CHECKED) ? (s_cfg.node_num ? s_cfg.node_num : 1u) : 0;

    const svc_mesh_tx_t r = s_e_dm ? svc_mesh_waypoint_send_to(&w, s_e_dm) : svc_mesh_waypoint_send(&w);
    if (r != SVC_MESH_TX_OK) {
        lv_label_set_text(s_e_err, wp_direct_error(r));
        lv_obj_set_hidden(s_e_err, false);
        return;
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

static void e_cancel_cb(lv_event_t *e)
{
    (void)e;
    os_view_pop();
}

static void e_kb_cb(int32_t height)
{
    if (s_e_root == NULL) return;
    int32_t pad = 0;
    if (height > 0) {
        lv_area_t a;
        lv_obj_get_coords(s_e_root, &a);
        pad = a.y2 - (lv_display_get_vertical_resolution(NULL) - height);
        if (pad < 0) pad = 0;
    }
    lv_obj_set_style_pad_bottom(s_e_root, 10 + pad, LV_PART_MAIN);
    lv_obj_update_layout(s_e_root);
}

static void e_gone(lv_event_t *e)
{
    (void)e;
    os_input_set_kb_cb(NULL);
    s_e_root = s_e_name = s_e_desc = s_e_name_cnt = s_e_desc_cnt = NULL;
    s_e_icon_img = s_e_icon_btn = s_e_chan_lbl = s_e_priv = s_e_err = s_e_send_lbl = NULL;
    s_e_lock_sw = s_e_exp_note = s_e_lock_row = NULL;
    for (int i = 0; i < 5; i++) s_e_chip[i] = NULL;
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

static void wp_editor_create(lv_obj_t *root)
{
    s_e_root = root;
    lv_obj_add_event_cb(root, e_gone, LV_EVENT_DELETE, NULL);
    os_input_set_kb_cb(e_kb_cb);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 8, LV_PART_MAIN);

    lv_obj_t *title = lv_label_create(root);
    lv_label_set_text(title, s_e_new ? M(M_WP_TITLE_NEW) : M(M_WP_TITLE_EDIT));
    lv_obj_set_style_text_font(title, &aether_font_32, LV_PART_MAIN);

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
    lv_obj_t *colA = form, *colB = form;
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

    /* WHERE: read-only. A pin is placed by choosing its place; to move one,
     * retract it and set another. */
    lv_obj_t *pos = row_card(colA);
    lv_obj_set_clickable(pos, false);
    char pv[64];
    snprintf(pv, sizeof pv, "%.5f  %.5f", s_e.lat / 1e7, s_e.lon / 1e7);
    line(pos, pv, 0xe6edf3);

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

    e_caption(colB, M(M_WP_DEST), NULL);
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
    if (s_e.locked_to) lv_obj_add_state(s_e_lock_sw, LV_STATE_CHECKED);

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
    s_e_dm = 0;
    /* First enabled channel, which is the primary in every configuration we ship. */
    for (int i = 0; i < MESH_CHANNEL_SLOTS; i++)
        if (s_cfg.channels[i].enabled) { s_e.channel = (uint8_t)i; break; }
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
    if (w == NULL || !mesh_wp_can_modify(w, s_cfg.node_num)) return;
    mesh_config_load(&s_cfg);
    s_e = *w;
    s_e_new = false;
    s_e_exp = -1;                                  /* keep its expiry unless one is chosen */
    s_e_dm = w->dm_node;                           /* resend to where it went the first time */
    s_e_map_origin = false;
    const os_view_t v = {.on_create = wp_editor_create};
    os_view_push(&v);
}

static void wp_edit_cb(lv_event_t *e) { (void)e; wp_edit_open_existing(s_wp); }

/* ---- sharing a waypoint in a direct chat -------------------------------- */

/* The direct conversations we can actually send to: they already exist (a share
 * is never how one starts), and we hold the other node's key. Newest first. */
static int direct_chats(uint32_t *nodes, uint32_t *last_s, int cap)
{
    int n = 0;
    for (int i = mesh_msgs_count() - 1; i >= 0 && n < cap; i--) {
        const mesh_hist_t *m = mesh_msgs_at(i);
        if (!m || !m->conv.dm || m->conv.node == 0 || !svc_mesh_can_dm(m->conv.node)) continue;
        bool seen = false;
        for (int k = 0; k < n; k++) if (nodes[k] == m->conv.node) { seen = true; break; }
        if (seen) continue;
        nodes[n] = m->conv.node;
        last_s[n] = m->time_s;
        n++;
    }
    return n;
}

/* From the direct thread: pick one of our pins and send it to this person. */
static void share_pick_cb(lv_event_t *e)
{
    const uint32_t id = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    os_modal_close();
    const svc_mesh_tx_t r = svc_mesh_waypoint_share(id, s_open.node);
    if (r != SVC_MESH_TX_OK && s_tx_err) lv_label_set_text(s_tx_err, r == SVC_MESH_TX_NO_SUCH ? M(M_WP_ERR_GONE) :
                                                                       r == SVC_MESH_TX_NO_CHAT ? M(M_WP_ERR_NOCHAT) :
                                                                       r == SVC_MESH_TX_NO_KEY ? M(M_DM_WAITKEY) : wp_tx_error(r));
    else if (s_tx_err) lv_label_set_text(s_tx_err, "");
}

static void share_open_cb(lv_event_t *e)
{
    (void)e;
    if (!s_open.dm) return;
    char who[64], t[200];
    node_label(s_open.node, who, sizeof who);
    lv_obj_t *card = os_modal_open(OS_MODAL_SHEET);
    snprintf(t, sizeof t, M(M_WP_PICK_TITLE), who);
    lv_obj_t *h = lv_label_create(card);
    lv_label_set_text(h, t);
    lv_label_set_long_mode(h, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(h, LV_PCT(100));
    lv_obj_set_style_text_font(h, &aether_font_32, LV_PART_MAIN);

    uint32_t ids[MESH_WPS_MAX];
    int n = 0;
    const uint32_t now = now_s();
    for (int i = 0; i < mesh_wps_count() && n < MESH_WPS_MAX; i++) {
        const mesh_wp_t *w = mesh_wps_at(i);
        if (w && mesh_wp_active(w, now)) ids[n++] = w->id;
    }
    if (n == 0) { modal_caption(card, M(M_WP_PICK_NONE)); return; }

    lv_obj_t *list = lv_obj_create(card);
    lv_obj_remove_style_all(list);
    lv_obj_set_width(list, LV_PCT(100));
    lv_obj_set_height(list, LV_SIZE_CONTENT);
    lv_obj_set_style_max_height(list, lv_display_get_vertical_resolution(NULL) * 50 / 100, LV_PART_MAIN);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list, 8, LV_PART_MAIN);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    for (int i = 0; i < n; i++) {
        const mesh_wp_t *w = mesh_wps_find(ids[i]);
        if (!w) continue;
        lv_obj_t *b = lv_button_create(list);
        lv_obj_set_size(b, LV_PCT(100), OS_ROW_MIN);
        lv_obj_set_style_bg_color(b, lv_color_hex(0x111827), LV_PART_MAIN);
        lv_obj_set_style_radius(b, 12, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
        lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(b, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(b, 12, LV_PART_MAIN);
        lv_obj_add_event_cb(b, share_pick_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)w->id);
        icon_slot(b, w->icon, 48, 34);
        lv_obj_t *nm = lv_label_create(b);
        lv_label_set_text(nm, w->name);
        lv_label_set_long_mode(nm, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_width(nm, 0);
        lv_obj_set_flex_grow(nm, 1);
        lv_obj_set_style_text_font(nm, &aether_font_26, LV_PART_MAIN);
        char dist[24];
        if (wp_dist_text(w, dist, sizeof dist)) {
            lv_obj_t *d = lv_label_create(b);
            lv_label_set_text(d, dist);
            lv_obj_set_style_text_font(d, &aether_font_20, LV_PART_MAIN);
            lv_obj_set_style_text_color(d, lv_color_hex(0x8a949e), LV_PART_MAIN);
        }
    }
    snprintf(t, sizeof t, M(M_WP_PICK_NOTE), who);
    modal_caption(card, t);
}

/* ---- the detail ---------------------------------------------------------- */

static void wp_detail_gone(lv_event_t *e)
{
    if (s_wp_detail_root == lv_event_get_target(e)) s_wp_detail_root = s_wp_err = NULL;
}

static void wp_detail_create(lv_obj_t *root)
{
    s_wp_detail_root = root;
    lv_obj_remove_event_cb(root, wp_detail_gone);
    lv_obj_add_event_cb(root, wp_detail_gone, LV_EVENT_DELETE, NULL);
    lv_obj_set_scrollable(root, true);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 8, LV_PART_MAIN);
    s_wp_err = NULL;
    dyn_reset(VIEW_DETAIL);

    const mesh_wp_t *w = mesh_wps_find(s_wp);
    if (w == NULL) { empty(root, M(M_NOPINS), M(M_NOPINS_HINT)); return; }
    svc_mesh_waypoint_seen(s_wp);       /* looking at it is what makes it seen */

    lv_obj_t *c = row_card(root);
    lv_obj_update_layout(root);
    lv_obj_set_clickable(c, false);
    const bool wide = lv_obj_get_width(root) > lv_obj_get_height(root);
    lv_obj_set_flex_flow(root, wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    if (wide) { lv_obj_set_width(c, 0); lv_obj_set_flex_grow(c, 1); }
    lv_obj_t *actions = lv_obj_create(root);
    lv_obj_remove_style_all(actions);
    lv_obj_set_clickable(actions, false);
    lv_obj_set_scrollable(actions, false);
    lv_obj_set_size(actions, wide ? 320 : LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(actions, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(actions, OS_TOUCH_GAP, 0);

    /* The heading: the pin's own glyph beside its name. */
    lv_obj_t *head = lv_obj_create(c);
    lv_obj_remove_style_all(head);
    lv_obj_set_size(head, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(head, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(head, 12, LV_PART_MAIN);
    lv_obj_set_scrollable(head, false);
    lv_obj_set_clickable(head, false);
    icon_slot(head, w->icon, 72, 56);
    lv_obj_t *nm = lv_label_create(head);
    lv_label_set_text(nm, w->name);
    lv_label_set_long_mode(nm, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(nm, 0);
    lv_obj_set_flex_grow(nm, 1);
    lv_obj_set_style_text_font(nm, &aether_font_32, LV_PART_MAIN);

    char v[160], who[64], ch[48], rel[80];
    snprintf(v, sizeof v, "%.5f  %.5f", w->lat / 1e7, w->lon / 1e7);
    kv(c, M(M_WP_POSITION), v);
    if (svc_mesh_fmt_relative(rel, sizeof rel, w->lat, w->lon)) {
        kv(c, M(M_WP_DISTANCE), rel);
        dyn_add(lv_obj_get_child(lv_obj_get_child(c, -1), 1), w->id, DYN_REL, VIEW_DETAIL);
    }
    chan_name(w->channel, ch, sizeof ch);
    kv(c, M(M_WP_CHANNEL), ch);
    kv(c, M(M_WP_BY), node_label(w->from, who, sizeof who));
    if (w->from == 0 && w->tx != MESH_WP_TX_NONE && wp_state_text(w->tx)[0])
        kv_col(c, M(M_WP_STATUS), wp_state_text(w->tx), wp_state_colour(w->tx));
    char exp[64];
    svc_mesh_fmt_expiry(exp, sizeof exp, w->expire_s, now_s());
    kv(c, M(M_WP_EXPIRES), exp);
    dyn_add(lv_obj_get_child(lv_obj_get_child(c, -1), 1), w->id, DYN_EXPIRY, VIEW_DETAIL);
    if (w->locked_to == 0) kv(c, M(M_WP_EDITING), M(M_WP_OPEN_TO_ALL));
    else if (w->locked_to == s_cfg.node_num) kv(c, M(M_WP_EDITING), M(M_WP_ONLY_YOU));
    else { snprintf(v, sizeof v, M(M_WP_LOCKED_BY), node_label(w->locked_to, who, sizeof who)); kv(c, M(M_WP_EDITING), v); }
    if (w->desc[0]) {
        lv_obj_t *d = line(c, w->desc, 0xe6edf3);
        lv_label_set_long_mode(d, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_style_pad_top(d, 8, LV_PART_MAIN);
    }

    const bool from_map = s_wp_map_origin && os_view_depth() == 2 && app_maps_has_return();
    if (from_map) big_button(actions, M(M_RETURN_MAP), 0x30363d, 0xe6edf3, wp_return_map_cb, NULL);
    else big_button(actions, M(M_SHOW_MAP), 0x1f3b63, 0xe6edf3, wp_map_cb, NULL);
    if (mesh_wp_can_modify(w, s_cfg.node_num))
        big_button(actions, M(M_WP_EDIT), 0x1f6feb, 0xffffff, wp_edit_cb, NULL);
    big_button(actions, M(M_WP_DELETE), 0x30363d, 0xff7b72, wp_delete_cb, NULL);
    s_wp_err = lv_label_create(actions);
    lv_obj_set_width(s_wp_err, LV_PCT(100));
    lv_label_set_long_mode(s_wp_err, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(s_wp_err, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_wp_err, lv_color_hex(0xf85149), LV_PART_MAIN);
    lv_obj_set_hidden(s_wp_err, true);

    lv_obj_remove_event_cb(root, node_layout);
    lv_obj_add_event_cb(root, node_layout, LV_EVENT_SIZE_CHANGED, NULL);
}

static void wp_open(uint32_t id)
{
    if (mesh_wps_find(id) == NULL) return;
    s_wp = id;
    s_wp_map_origin = false;
    const os_view_t v = {.on_create = wp_detail_create};
    os_view_push(&v);
}

/* ---- the Pins tab -------------------------------------------------------- */

static bool s_pins;                              /* the Pins tab rather than conversations */
static bool s_gnss_held;                         /* this app holds the receiver for distances */
EXT_RAM_BSS_ATTR static uint32_t s_pin_ids[MESH_WPS_MAX];
static int  s_pin_n;
static lv_obj_t *s_pin_btn;

static void pins_collect(void)
{
    s_pin_n = 0;
    const uint32_t now = now_s();
    for (int i = 0; i < mesh_wps_count() && s_pin_n < MESH_WPS_MAX; i++) {
        const mesh_wp_t *w = mesh_wps_at(i);
        if (w && mesh_wp_active(w, now)) s_pin_ids[s_pin_n++] = w->id;
    }
}

static void pin_click_cb(lv_event_t *e)
{
    if (os_list_click_blocked(s_list, e)) return;
    wp_open((uint32_t)(uintptr_t)lv_event_get_user_data(e));
}

static void pin_row(lv_obj_t *parent, int index, void *user)
{
    (void)user;
    if (index < 0 || index >= s_pin_n) return;
    const mesh_wp_t *w = mesh_wps_find(s_pin_ids[index]);
    if (w == NULL) return;

    lv_obj_t *card = row_card(parent);
    lv_obj_set_height(card, 128);
    lv_obj_set_clickable(card, true);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(card, 12, LV_PART_MAIN);
    lv_obj_add_event_cb(card, pin_click_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)w->id);

    icon_slot(card, w->icon, 56, 42);

    lv_obj_t *mid = lv_obj_create(card);
    lv_obj_remove_style_all(mid);
    lv_obj_set_width(mid, 0);
    lv_obj_set_flex_grow(mid, 1);
    lv_obj_set_height(mid, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(mid, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(mid, 2, LV_PART_MAIN);
    lv_obj_set_scrollable(mid, false);
    lv_obj_set_clickable(mid, false);
    char sub[160], who[64], ch[48], age[40];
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
    lv_obj_set_style_text_color(nl, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    lv_obj_set_flex_grow(nl, 0);
    lv_obj_set_style_max_width(nl, LV_PCT(80), LV_PART_MAIN);
    if (w->locked_to) {
        lv_obj_t *lk = lv_label_create(nrow);
        lv_label_set_text(lk, AETHER_SYM_LOCK);
        lv_obj_set_style_text_font(lk, &aether_icons_20, LV_PART_MAIN);
        lv_obj_set_style_text_color(lk, lv_color_hex(0x8a949e), LV_PART_MAIN);
    }
    if (w->from == 0) {
        const char *st = wp_state_text(w->tx);
        snprintf(sub, sizeof sub, "%s%s%s", M(M_YOU), st[0] ? " · " : "", st);
        lv_obj_t *s = line(mid, sub, wp_state_colour(w->tx));
        lv_obj_set_style_text_font(s, &aether_font_20, LV_PART_MAIN);
    } else {
        chan_name(w->channel, ch, sizeof ch);
        age[0] = '\0';
        if (w->changed_s && now_s() >= w->changed_s) svc_mesh_fmt_age(age, sizeof age, now_s() - w->changed_s);
        snprintf(sub, sizeof sub, "%s · %s%s%s", node_label(w->from, who, sizeof who), ch,
                 age[0] ? " · " : "", age);
        lv_obj_t *s = line(mid, sub, 0x8a949e);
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
        lv_obj_set_style_text_color(d, lv_color_hex(0xe6edf3), LV_PART_MAIN);
        dyn_add(d, w->id, DYN_DIST, VIEW_LIST);
    }
    char exp[64];
    svc_mesh_fmt_expiry(exp, sizeof exp, w->expire_s, now_s());
    lv_obj_t *x = lv_label_create(right);
    lv_label_set_text(x, exp);
    lv_obj_set_style_text_font(x, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(x, lv_color_hex(0x8a949e), LV_PART_MAIN);
    dyn_add(x, w->id, DYN_EXPIRY, VIEW_LIST);
}

static void pin_here_cb(lv_event_t *e)
{
    (void)e;
    int32_t lat, lon;
    if (!svc_mesh_own_position(&lat, &lon)) return;
    wp_edit_open_new(lat, lon, false);
}

/* The button says why it cannot be pressed rather than sitting dead. */
static void pins_sync_btn(void)
{
    if (s_pin_btn == NULL) return;
    int32_t lat, lon;
    const bool fix = svc_mesh_own_position(&lat, &lon);
    lv_label_set_text(lv_obj_get_child(s_pin_btn, 0), fix ? M(M_PIN_HERE) : M(M_PIN_NOFIX));
    if (fix) lv_obj_remove_state(s_pin_btn, LV_STATE_DISABLED);
    else     lv_obj_add_state(s_pin_btn, LV_STATE_DISABLED);
}

static void pins_build(lv_obj_t *root)
{
    pins_collect();
    if (s_pin_n == 0) {
        empty(root, M(M_NOPINS), M(M_NOPINS_HINT));
    } else {
        s_list = os_list_create(root);
        os_list_set_virtual(s_list, 136);
        os_list_set(s_list, s_pin_n, pin_row, NULL);
        lv_obj_set_flex_grow(s_list, 1);
    }
    const int hidden = mesh_wps_count() - s_pin_n;
    if (hidden > 0) {
        char t[64];
        snprintf(t, sizeof t, M(M_PIN_EXPIRED), hidden);
        lv_obj_t *l = line(root, t, 0x6e7681);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_obj_set_style_text_font(l, &aether_font_20, LV_PART_MAIN);
    }
    s_pin_btn = big_button(root, M(M_PIN_HERE), 0x1f3b63, 0xe6edf3, pin_here_cb, NULL);
    pins_sync_btn();
}

/* Handed over by the map: a card's Detail button, and a long press. */
static void map_open_wp(uint32_t id)
{
    if (mesh_wps_find(id) == NULL) return;
    s_wp = id;
    os_app_open("meshtastic");
    if (strcmp(os_app_current(), "meshtastic") != 0) return;
    s_wp_map_origin = true;
    const os_view_t v = {.on_create = wp_detail_create, .on_back = wp_back};
    os_view_push(&v);
}

static void map_new_wp(double lat, double lon)
{
    os_app_open("meshtastic");
    if (strcmp(os_app_current(), "meshtastic") != 0) return;
    wp_edit_open_new((int32_t)(lat * 1e7 + (lat < 0 ? -0.5 : 0.5)),
                     (int32_t)(lon * 1e7 + (lon < 0 ? -0.5 : 0.5)), true);
}

/* ---------------------------------------------------------------- screen -- */

static void rebuild(lv_obj_t *root);
static void live_tick(lv_timer_t *t);
static lv_timer_t *s_live_timer;
static uint32_t    s_seen_rev;
static uint32_t    s_seen_nodes_rev;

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
    if (s_list) os_list_set(s_list, s_idx_n, node_row, NULL);
}

static void search_cb(lv_event_t *e)
{
    lv_obj_t *ta = lv_event_get_target(e);
    const char *t = lv_textarea_get_text(ta);
    snprintf(s_search, sizeof s_search, "%s", t ? t : "");

    if (s_search_timer != NULL) lv_timer_delete(s_search_timer);
    s_search_timer = lv_timer_create(search_apply, 300, NULL);
}

static void sort_cb(lv_event_t *e)
{
    s_sort = (node_sort_t)(intptr_t)lv_event_get_user_data(e);
    if (s_main_root) rebuild(s_main_root);
}

static void favonly_cb(lv_event_t *e)
{
    (void)e;
    s_fav_only = !s_fav_only;
    if (s_main_root) rebuild(s_main_root);
}

/* Amber when on, matching the star on a favourite row and the pin button in
 * the node detail — the same idea should not be three colours. */
static void favonly_chip(lv_obj_t *bar)
{
    lv_obj_t *b = lv_button_create(bar);
    lv_obj_set_height(b, OS_CHIP_H);
    lv_obj_set_ext_click_area(b, OS_CHIP_EXT);
    lv_obj_set_style_bg_color(b, lv_color_hex(s_fav_only ? 0xd29922 : 0x21262d),
                              LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(b, 16, LV_PART_MAIN);
    lv_obj_set_style_radius(b, OS_CHIP_H / 2, LV_PART_MAIN);
    lv_obj_add_event_cb(b, favonly_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, M(M_FAV_ONLY));
    lv_obj_set_style_text_font(l, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(l,
        lv_color_hex(s_fav_only ? 0x1c1917 : 0x8a949e), LV_PART_MAIN);
    lv_obj_center(l);
}

/* The tab chips call tab_cb; these call sort_cb. Same shape, different verb --
 * a chip that changed the sort AND the tab because it shared a handler is the
 * sort of thing that only shows up under a finger. */
static void sort_chip(lv_obj_t *bar, const char *text, bool on, node_sort_t which)
{
    lv_obj_t *b = lv_button_create(bar);
    lv_obj_set_height(b, OS_CHIP_H);
    lv_obj_set_ext_click_area(b, OS_CHIP_EXT);
    lv_obj_set_style_bg_color(b, lv_color_hex(on ? 0x1f6feb : 0x21262d), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(b, 16, LV_PART_MAIN);
    lv_obj_set_style_radius(b, OS_CHIP_H / 2, LV_PART_MAIN);
    lv_obj_add_event_cb(b, sort_cb, LV_EVENT_CLICKED, (void *)(intptr_t)which);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(on ? 0xffffff : 0x8a949e), LV_PART_MAIN);
    lv_obj_center(l);
}

static void tab_cb(lv_event_t *e)
{
    const int which = (int)(intptr_t)lv_event_get_user_data(e);
    if (which < 0)       { s_nodes = true;  s_pins = false; }
    else if (which == 3) { s_nodes = false; s_pins = true; }
    else                 { s_nodes = false; s_pins = false; s_tab = which; }
    if (s_main_root) rebuild(s_main_root);
}

static void chip(lv_obj_t *bar, const char *text, bool on, int which)
{
    lv_obj_t *b = lv_button_create(bar);
    /* A chip: 64 px drawn, 88 px reached — os_metrics.h. It was 31 px tall,
     * 2.5 mm; 96 was the over-correction, four pills the size of the messages
     * underneath them. */
    lv_obj_set_height(b, OS_CHIP_H);
    lv_obj_set_ext_click_area(b, OS_CHIP_EXT);
    lv_obj_set_style_bg_color(b, lv_color_hex(on ? 0x1f6feb : 0x21262d), LV_PART_MAIN);
    lv_obj_set_style_radius(b, 12, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(b, 18, LV_PART_MAIN);
    /* "All" is three letters: without a floor it drew 59 px wide, 83 reached. */
    lv_obj_set_style_min_width(b, OS_CHIP_H, LV_PART_MAIN);
    lv_obj_set_style_radius(b, OS_CHIP_H / 2, LV_PART_MAIN);
    lv_obj_add_event_cb(b, tab_cb, LV_EVENT_CLICKED, (void *)(intptr_t)which);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, &aether_font_20, LV_PART_MAIN);   /* §7: caption */
    lv_obj_set_style_text_color(l, lv_color_hex(on ? 0xffffff : 0x8a949e), LV_PART_MAIN);
    lv_obj_center(l);
}

static void rebuild(lv_obj_t *root)
{
    s_main_root = root;
    /* Whatever this draw is about to show IS the current revision -- recorded
     * here so the watcher below does not immediately redraw it again. */
    s_seen_rev = mesh_msgs_revision();
    s_seen_nodes_rev = mesh_nodedb_revision();
    s_seen_wps_rev = mesh_wps_revision();
    s_pin_btn = NULL;
    dyn_reset(VIEW_LIST);
    if (s_live_timer == NULL) s_live_timer = lv_timer_create(live_tick, 700, NULL);
    /* Re-read: a channel added in Settings while this app was open would
     * otherwise not exist as far as the list is concerned. */
    mesh_config_load(&s_cfg);
    os_swipe_close_open();
    s_list = NULL;
    lv_obj_clean(root);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 8, LV_PART_MAIN);

    lv_obj_t *bar = lv_obj_create(root);
    lv_obj_set_size(bar, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(bar, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(bar, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(bar, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(bar, OS_CHIP_GAP, LV_PART_MAIN);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    /* Translated chips can exceed the portrait width. Keep the list below
     * fixed while the sections scroll along their own row. */
    lv_obj_set_scroll_dir(bar, LV_DIR_HOR);
    lv_obj_set_scrollbar_mode(bar, LV_SCROLLBAR_MODE_OFF);

    chip(bar, M(M_ALL),      !s_nodes && !s_pins && s_tab == 0, 0);
    chip(bar, M(M_CHANNELS), !s_nodes && !s_pins && s_tab == 1, 1);
    chip(bar, M(M_DIRECTS),  !s_nodes && !s_pins && s_tab == 2, 2);
    chip(bar, M(M_NODES),    s_nodes,               -1);
    chip(bar, M(M_PINS),     s_pins,                 3);

    if (s_pins) { pins_build(root); return; }

    if (s_nodes) {
        rebuild_index();
        if (s_idx_n == 0 && s_search[0] == '\0' && !s_fav_only) {
            empty(root, M(M_NONODES), M(M_QUIET)); return;
        }

        s_search_ta = lv_textarea_create(root);
        lv_obj_set_width(s_search_ta, LV_PCT(100));
        lv_textarea_set_one_line(s_search_ta, true);
        lv_textarea_set_placeholder_text(s_search_ta, M(M_SEARCH));
        lv_textarea_set_max_length(s_search_ta, (uint32_t)sizeof s_search - 1);
        lv_textarea_set_text(s_search_ta, s_search);
        lv_obj_add_event_cb(s_search_ta, search_cb, LV_EVENT_VALUE_CHANGED, NULL);
        os_input_bind(s_search_ta);

        lv_obj_t *sb = lv_obj_create(root);
        lv_obj_set_size(sb, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_style_bg_opa(sb, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(sb, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(sb, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_column(sb, OS_CHIP_EXT, LV_PART_MAIN);
        lv_obj_set_flex_flow(sb, LV_FLEX_FLOW_ROW);
        lv_obj_set_scroll_dir(sb, LV_DIR_HOR);
        lv_obj_set_scrollbar_mode(sb, LV_SCROLLBAR_MODE_OFF);
        sort_chip(sb, M(M_SORT_RECENT), s_sort == SORT_RECENT, SORT_RECENT);
        sort_chip(sb, M(M_SORT_NAME),   s_sort == SORT_NAME,   SORT_NAME);
        sort_chip(sb, M(M_SORT_HOPS),   s_sort == SORT_HOPS,   SORT_HOPS);
        sort_chip(sb, M(M_SORT_SIGNAL), s_sort == SORT_SIGNAL, SORT_SIGNAL);
        favonly_chip(sb);

        rebuild_index();
        if (s_idx_n == 0) {
            /* Saying "nothing matched" while a filter is quietly on is how
             * somebody concludes the mesh is empty. */
            empty(root, M(M_NOMATCH),
                  s_fav_only ? M(M_NOMATCH_FAV) : M(M_NOMATCH_HINT));
            return;
        }
        s_list = os_list_create(root);
        os_list_set_virtual(s_list, 144);
        os_list_set(s_list, s_idx_n, node_row, NULL);
        return;
    }

    collect_convs();
    if (s_conv_n == 0) { empty(root, M(M_NOMSG), M(M_QUIET)); return; }
    s_list = os_list_create(root);
    /* At most CONV_MAX (24) cards: the normal list fits them in one page and
     * lets each card follow its one- or two-line preview instead of a fixed pitch. */
    os_list_set(s_list, s_conv_n, conv_row, NULL);
    /* Keyboard focus restoration needs the new cards' settled rectangles. */
    lv_obj_update_layout(root);
}

static void on_create(lv_obj_t *root)
{
    s_map_origin = false;
    s_wp_map_origin = false;
    s_nodes = false;
    s_pins = false;
    s_tab = 0;
    mesh_config_load(&s_cfg);
    svc_mesh_waypoints_load();
    /* A distance needs a fix, and a fix needs the receiver held while this app is
     * open -- only when the user has GPS on at all, which is theirs to decide. */
    if (svc_gnss_enabled() && !s_gnss_held) { svc_gnss_acquire(); s_gnss_held = true; }
    /* When the radio has run, svc_mesh already restored these stores. When it
     * has never run (radio disabled), the app still needs the card history.
     * Never reload a populated live store: the card can lag reception by a
     * minute and a reload would erase the very message that notified us. */
    static bool opened_once;
    if (!opened_once) {
        opened_once = true;
        if (mesh_nodedb_count() == 0) mesh_nodedb_load(now_s());
        if (mesh_msgs_count() == 0) mesh_msgs_load(now_s());
    }

    /* Opened from a notification? Then go where it points rather than to the
     * list — the reference is consumed, so opening the app by hand afterwards
     * lands here as usual. */
    const char *ref = os_notify_take_ref("meshtastic");
    mesh_conv_t target = {0};
    bool open_thread = false;
    uint32_t open_wp = 0;
    if (ref != NULL && ref[0] == 'w') {
        /* A waypoint notification: its detail, or the Pins tab for the summary. */
        s_pins = true;
        if (strlen(ref) == 9) {
            char *end;
            const unsigned long id = strtoul(ref + 1, &end, 16);
            if (*end == '\0' && id > 0 && id <= UINT32_MAX) open_wp = (uint32_t)id;
        }
    } else if (ref != NULL && ref[0] != '\0') {
        s_nodes = false;
        s_tab = (ref[0] == 'd') ? 2 : (ref[0] == 'c' ? 1 : 0);
        if (ref[0] == 'd' && strlen(ref) == 9) {
            char *end;
            unsigned long node = strtoul(ref + 1, &end, 16);
            if (*end == '\0' && node > 0 && node <= UINT32_MAX) {
                target.dm = true;
                target.node = (uint32_t)node;
                open_thread = true;
            }
        } else if (ref[0] == 'c') {
            char *end;
            unsigned long channel = strtoul(ref + 1, &end, 10);
            if (end != ref + 1 && *end == '\0' && channel < MESH_CHANNEL_SLOTS) {
                target.channel = (uint8_t)channel;
                open_thread = true;
            }
        }
    }

    rebuild(root);
    if (open_wp) wp_open(open_wp);
    if (open_thread) {
        s_open = target;
        const os_view_t v = {.on_create = thread_create};
        os_view_push(&v);
    }
}

/* THE LIST REDRAWS ITSELF WHEN THE MESH MOVES.
 *
 * It did not: standing on the conversation list while a message arrived showed
 * the old list, with the old unread counts and the old delivery marks, until
 * the app was left and re-entered. Everything needed was already in the store;
 * nothing was looking.
 *
 * Gated on the store's revision rather than done every tick. Rebuilding this
 * list unconditionally at 1 Hz would throw away the scroll position and redo
 * the whole index for nothing, which is the shape of the bug that made the
 * node search unusable. */
static void live_tick(lv_timer_t *t)
{
    (void)t;
    if (s_main_root == NULL) return;
    pins_sync_btn();                 /* a fix arriving enables the button */
    {
        /* Expiries, ages and distances tick on their own; a pin that lapsed has
         * to leave the view it is in. */
        const unsigned lapsed = dyn_tick();
        if ((lapsed & (1u << VIEW_THREAD)) && s_thread_root) thread_sync();
        if ((lapsed & (1u << VIEW_DETAIL)) && s_wp_detail_root) {
            lv_obj_clean(s_wp_detail_root);
            wp_detail_create(s_wp_detail_root);
        }
        if ((lapsed & (1u << VIEW_LIST)) && s_pins && s_thread_root == NULL && os_view_depth() == 1) {
            rebuild(s_main_root);
            return;
        }
    }
    {
        const uint32_t wrev = mesh_wps_revision();
        if (wrev != s_seen_wps_rev) {
            s_seen_wps_rev = wrev;
            if (s_wp_detail_root) {
                const int32_t y = lv_obj_get_scroll_y(s_wp_detail_root);
                lv_obj_clean(s_wp_detail_root);
                wp_detail_create(s_wp_detail_root);
                lv_obj_update_layout(s_wp_detail_root);
                lv_obj_scroll_to_y(s_wp_detail_root, y, LV_ANIM_OFF);
                return;
            }
            /* Nothing pushed over the list: it is on screen and stale. */
            if (s_pins && s_thread_root == NULL && os_view_depth() == 1) { rebuild(s_main_root); return; }
        }
    }
    /* A thread on top owns the screen; the list underneath is redrawn by
     * on_resume() when it comes back. Rebuilding it here would be work nobody
     * can see, once per message. */
    if (s_thread_root != NULL) return;
    const uint32_t rev = mesh_msgs_revision();
    const uint32_t nodes_rev = mesh_nodedb_revision();
    if (rev == s_seen_rev && nodes_rev == s_seen_nodes_rev) return;
    s_seen_rev = rev;
    s_seen_nodes_rev = nodes_rev;
    if (s_detail_root && !s_trace_root) {
        const int32_t y = lv_obj_get_scroll_y(s_detail_root);
        lv_obj_clean(s_detail_root);
        node_detail_create(s_detail_root);
        lv_obj_update_layout(s_detail_root);
        lv_obj_scroll_to_y(s_detail_root, y, LV_ANIM_OFF);
        return;
    }
    if (s_nodes && s_list != NULL) {
        rebuild_index();
        os_list_update(s_list, s_idx_n, node_row, NULL);
        return;
    }
    /* Adaptive cards need the scroll offset restored before keyboard focus
     * looks for the rebuilt control at the old on-screen position. */
    const int32_t y = s_list ? lv_obj_get_scroll_y(s_list) : 0;
    rebuild(s_main_root);
    if (s_list) lv_obj_scroll_to_y(s_list, y, LV_ANIM_OFF);
}

static void on_resume(void)
{
    if (s_main_root != NULL) rebuild(s_main_root);
}

static void on_destroy(void)
{
    os_swipe_close_open();
    /* Every pointer this file keeps into the tree, dropped together. A stale
     * one is how a screen ends up drawn into another screen. */
    s_list = NULL;
    if (s_search_timer) { lv_timer_delete(s_search_timer); s_search_timer = NULL; }
    if (s_live_timer)   { lv_timer_delete(s_live_timer);   s_live_timer = NULL; }
    if (s_trace_timer)  { lv_timer_delete(s_trace_timer); s_trace_timer = NULL; }
    if (s_trace_wake_held) { os_power_wake_unlock(); s_trace_wake_held = false; }
    s_trace_countdown = NULL;
    s_trace_root = NULL;
    s_main_root = s_detail_root = NULL;
    s_wp_detail_root = s_wp_err = s_pin_btn = NULL;
    if (s_gnss_held) { svc_gnss_release(); s_gnss_held = false; }
    s_thread_root = s_compose_bar = s_compose = s_tx_err = s_share_btn = NULL;
    s_search_ta = NULL;
}

static const char *app_name(void) { return M(M_APP); }

static const os_app_t APP = {
    .id         = "meshtastic",
    .name       = app_name,
    .icon       = AETHER_SYM_MESH,
    .color      = 0x7048e8,
    .needs_sd   = true,          /* messages and the node list live on the card */
    .on_create  = on_create,
    .on_destroy = on_destroy,
    /* WITHOUT THIS THE UNREAD BADGE NEVER CLEARED. os_core.h warns about
     * exactly this case in as many words: os_view_pop() reveals the root as it
     * was left rather than rebuilding it, so a list whose rows a detail view
     * can change shows stale ones. Reading a conversation marks it read and the
     * badge beside it kept its old number until the app was closed. */
    .on_resume  = on_resume,
    .notifies = true,
};

/* Handed a node number by the map's card. The map knows where the dot is; only
 * this app knows the rest, and this is the way in without Home > Meshtastic >
 * Nodes > find the row again for a node already under the thumb. */
static void map_open_node(uint32_t num)
{
    const mesh_node_t *n = mesh_nodedb_find(num);
    if (n == NULL) return;
    s_node_whois_asked = svc_mesh_request_recent_nodeinfo(num);
    s_node = num;

    os_app_open("meshtastic");
    /* It can refuse -- the app is gated on the microSD -- and pushing the
     * detail anyway would stack it on whatever app is still in front. */
    if (strcmp(os_app_current(), "meshtastic") != 0) return;
    s_map_origin = true;
    const os_view_t v = {.on_create = node_detail_create, .on_back = node_back};
    os_view_push(&v);
}

#ifdef AETHER_SIM
void app_meshtastic_sim_editor_name(const char *name)
{
    if (s_e_name) lv_textarea_set_text(s_e_name, name);
}
void app_meshtastic_sim_editor_dest(void) { if (s_e_root) e_chan_cb(NULL); }
#endif

void app_meshtastic_register(void)
{
    os_app_register(&APP);
    app_maps_set_mesh_handler(map_open_node);
    app_maps_set_waypoint_handler(map_open_wp, map_new_wp);
}
