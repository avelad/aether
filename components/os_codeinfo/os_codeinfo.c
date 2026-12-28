#include "os_codeinfo.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_maps.h"
#include "lvgl.h"
#include "os_clipboard.h"
#include "aether_font.h"
#include "os_fmt.h"
#include "os_metrics.h"
#include "os_input.h"
#include "os_core.h"
#include "os_i18n.h"
#include "mesh_config.h"
#include "mesh_url.h"
#include "svc_mesh.h"
#include "svc_net.h"
#include "net_creds.h"
#include <time.h>
#include "os_notes_import.h"
#include "app_contacts.h"
#include "vcard.h"
#include "app_calendar.h"
#include "ical.h"
#include "os_palette.h"
#include "os_time.h"
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#else
#define EXT_RAM_BSS_ATTR
#endif

typedef enum {
    K_WIFI,
    K_GEO,
    K_URL,
    K_TEL,
    K_SMS,
    K_CONTACT,
    K_EVENT,
    K_TEXT,
    K_MESH,
    K_UNKNOWN
} kind_t;

#include "os_codeinfo_i18n_T.inc"

static const int KIND[] = {T_KIND_WIFI, T_KIND_GEO, T_KIND_URL, T_KIND_TEL, T_KIND_SMS, T_KIND_CONTACT,
    T_KIND_EVENT, T_KIND_TEXT, T_KIND_MESH, T_KIND_UNKNOWN};

static const char *pick(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}

static char *s_payload;
static bool s_pass_shown;
/* The channel table grows beyond stock Meshtastic's eight slots. Keep decoded
 * QR/config workspaces in PSRAM instead of consuming most of the LVGL stack. */
EXT_RAM_BSS_ATTR static mesh_url_t s_mesh_url_work;
EXT_RAM_BSS_ATTR static mesh_config_t s_mesh_config_current;
EXT_RAM_BSS_ATTR static mesh_config_t s_mesh_config_next;

static bool starts(const char *s, const char *p)
{
    size_t n = strlen(p);
    return strncasecmp(s, p, n) == 0;
}

static kind_t classify(const char *p)
{
    if (!p || !*p) {
        return K_UNKNOWN;
    }
    if (starts(p, "WIFI:")) {
        return K_WIFI;
    }
    if (starts(p, "geo:")) {
        return K_GEO;
    }
    /* Before K_URL, because a channel link IS a URL and calling it "Link" would
     * hide the only thing about it that matters. */
    if (strstr(p, "meshtastic.org/e/#") != NULL) {
        return K_MESH;
    }
    if (starts(p, "http://") || starts(p, "https://")) {
        return K_URL;
    }
    if (starts(p, "tel:")) {
        return K_TEL;
    }
    if (starts(p, "sms:") || starts(p, "smsto:")) {
        return K_SMS;
    }
    if (starts(p, "MECARD:") || starts(p, "BEGIN:VCARD")) {
        return K_CONTACT;
    }
    /* Bare, as the zxing-style generators write it, or wrapped the way a
     * calendar exports one. */
    if (starts(p, "BEGIN:VEVENT") || (starts(p, "BEGIN:VCALENDAR") && strstr(p, "BEGIN:VEVENT"))) {
        return K_EVENT;
    }
    /* Anything that is only printable text is text; anything else is a format
     * we do not know, and saying so is better than calling it text. */
    for (const unsigned char *q = (const unsigned char *)p; *q; q++) {
        if (*q < 0x20 && *q != '\n' && *q != '\t') {
            return K_UNKNOWN;
        }
    }
    return K_TEXT;
}

const char *os_codeinfo_kind(const char *payload)
{
    kind_t k = classify(payload);
    return k == K_UNKNOWN ? NULL : pick(KIND[k]);
}

/* Pull `key:` out of a WIFI: or MECARD: payload, honouring the backslash the
 * formats use to escape their own separators. */
static void field(const char *p, const char *key, char *out, size_t cap)
{
    out[0] = '\0';
    const char *s = p;
    size_t kl = strlen(key);
    while (*s) {
        if (strncasecmp(s, key, kl) == 0) {
            s += kl;
            size_t n = 0;
            while (*s && *s != ';' && n + 1 < cap) {
                if (*s == '\\' && s[1]) {
                    s++;
                }
                out[n++] = *s++;
            }
            out[n] = '\0';
            return;
        }
        if (*s == '\\' && s[1]) {
            s++;
        }
        s++;
    }
}

/* --- the screen ----------------------------------------------------------- */

static lv_obj_t *s_pass_val;
static char s_pass[128];

static void key_row(lv_obj_t *card, const char *k, const char *v, lv_obj_t **val_out)
{
    lv_obj_t *kl = lv_label_create(card);
    lv_label_set_text(kl, k);
    lv_obj_set_style_text_color(kl, lv_color_hex(OS_C_FAINT), LV_PART_MAIN);
    lv_obj_set_style_pad_top(kl, 8, LV_PART_MAIN);
    lv_obj_t *vl = lv_label_create(card);
    lv_label_set_text(vl, v);
    lv_label_set_long_mode(vl, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(vl, LV_PCT(100));
    lv_obj_set_style_text_color(vl, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
    if (val_out) {
        *val_out = vl;
    }
}

static lv_obj_t *card_of(lv_obj_t *root)
{
    lv_obj_t *c = lv_obj_create(root);
    lv_obj_set_width(c, LV_PCT(100));
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(c, lv_color_hex(OS_C_WELL), LV_PART_MAIN);
    lv_obj_set_style_border_width(c, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(c, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_all(c, 12, LV_PART_MAIN);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(c, false);
    lv_obj_set_clickable(c, false);
    return c;
}

static void copy_cb(lv_event_t *e)
{
    os_clipboard_set(lv_event_get_user_data(e));
}

static void maps_cb(lv_event_t *e)
{
    (void)e;
    double lat = 0;
    double lon = 0;
    if (sscanf(s_payload + 4, "%lf,%lf", &lat, &lon) == 2) {
        app_maps_focus(lat, lon, NULL);
    }
}

/* Joining is the one action here that changes the device, so it is spelled out.
 *
 * ADD mode touches only the channel slots. REPLACE mode is what the sender
 * meant by handing over a whole configuration, and it takes the radio settings
 * with it — which is why the row above says which one arrived before the button
 * is pressed.
 *
 * A channel arriving with a preset we cannot run (the two 500 kHz ones cannot
 * fit EU868) keeps OUR preset rather than storing a setting the radio would
 * silently ignore. */
/* Joining is one call, and deliberately not spelled out here.
 *
 * mesh_url_join() holds the slot-filling rules in the component that owns them, where they are host-tested: add
 * mode never touches slot 0 or the radio settings, a channel whose name we
 * already have is updated rather than duplicated, and a full list refuses
 * instead of evicting somebody. Two copies of that would drift, and the copy
 * that drifted would be the one nothing tests.
 */
static void (*s_mesh_applied)(void);
static lv_obj_t *s_mesh_error;

/* Always prepare a copy. Reject a partial import rather than saving the first
 * few channels and silently dropping the rest of an invitation. */
static bool mesh_import_prepare(const mesh_url_t *u, mesh_config_t *next)
{
    mesh_config_load(next);
    int placed = 0;
    return mesh_url_join(u, next, &placed) && placed == u->channel_count;
}
static const char *mesh_import_error(const mesh_url_t *u)
{
    if (!u->channel_count) {
        return pick(T_MESH_INVALID);
    }
    return pick(u->add_only ? T_MESH_FULL : T_MESH_UNSUPPORTED);
}

static void mesh_join_cb(lv_event_t *e)
{
    (void)e;
    if (!mesh_url_decode(s_payload, &s_mesh_url_work)) {
        if (s_mesh_error) {
            lv_label_set_text(s_mesh_error, pick(T_MESH_INVALID));
        }
        return;
    }
    if (!mesh_import_prepare(&s_mesh_url_work, &s_mesh_config_next)) {
        if (s_mesh_error) {
            lv_label_set_text(s_mesh_error, mesh_import_error(&s_mesh_url_work));
        }
        return;
    }
    if (!mesh_config_save(&s_mesh_config_next)) {
        if (s_mesh_error) {
            lv_label_set_text(s_mesh_error, pick(T_MESH_SAVE_ERROR));
        }
        return;
    }
    svc_mesh_reconfigure();
    void (*applied)(void) = s_mesh_applied;
    os_view_pop();
    if (applied) {
        applied();
    }
}

/* JOINING FROM A CODE IS THE SAME JOIN AS FROM SETTINGS, deliberately: the
 * password is remembered the same way, svc_net_wifi_join() switches the radio
 * on through os_radio_set() so Remote ID goes off in the one place that owns
 * that rule, and the phases are the ones the Settings screen shows.
 *
 * The cost is stated ON the button's own note rather than behind a warning
 * screen. Settings has a screen for it because you arrive there having decided
 * to join something; here you arrive having pointed a camera at a sticker, and
 * a second full-screen interstitial between the code and the answer is how
 * people learn to tap through warnings. */
static void wifi_join_cb(lv_event_t *e)
{
    (void)e;
    char ssid[NET_SSID_MAX];
    field(s_payload, "S:", ssid, sizeof ssid);
    if (ssid[0] == '\0') {
        return;
    }

    /* Remembered on the ATTEMPT, like the Settings form, and for the same
     * reason: a join that fails because the network is out of range must not
     * cost somebody the password they just scanned. */
    net_creds_load();
    net_creds_put(ssid, s_pass, "", "", (uint32_t)time(NULL));
    net_creds_save();

    svc_net_wifi_join(ssid, s_pass);
    os_view_pop();
}

static void note_cb(lv_event_t *e)
{
    (void)e;
    os_notes_import(s_payload);
}

static void contact_cb(lv_event_t *e)
{
    (void)e;
    app_contacts_create_from(s_payload);
}

static void event_cb(lv_event_t *e)
{
    (void)e;
    app_calendar_create_from(s_payload);
}

static bool event_of(const char *p, ical_event_t *e)
{
    return ical_parse(p, strlen(p), e, 1) == 1 && e->start.year != 0;
}

/* "sábado 10 oct 2026": the full weekday, because the short one is the
 * calendar grid's single letter and "S" names two days. */
static void fmt_day(const ical_dt_t *d, char *out, size_t cap)
{
    const long dn = ical_day_number(d);
    const int wd = (int)(((dn % 7) + 7 + 3) % 7);      /* 1970-01-01 was a Thursday */
    snprintf(
        out, cap, "%s %d %s %d", os_time_weekday_name(wd), d->day, os_time_month_abbr(d->month), d->year);
}

static void fmt_hm(const ical_dt_t *d, char *out, size_t cap)
{
    if (os_time_is_24h()) {
        snprintf(out, cap, "%02d:%02d", d->hour, d->minute);
        return;
    }
    int h = d->hour % 12;
    snprintf(out, cap, "%d:%02d %s", h ? h : 12, d->minute, d->hour < 12 ? "AM" : "PM");
}

/* Start to end in one line; the end's date only when it is another day. */
static void fmt_when(const ical_event_t *e, char *out, size_t cap)
{
    char d0[48];
    char d1[48];
    char h0[16];
    char h1[16];
    fmt_day(&e->start, d0, sizeof d0);
    const bool other_day = e->end.year && ical_day_number(&e->end) != ical_day_number(&e->start);
    if (other_day) {
        fmt_day(&e->end, d1, sizeof d1);
    }
    if (e->all_day) {
        if (other_day) {
            snprintf(out, cap, "%s – %s", d0, d1);
        } else {
            snprintf(out, cap, "%s · %s", d0, pick(T_ALL_DAY));
        }
        return;
    }
    fmt_hm(&e->start, h0, sizeof h0);
    fmt_hm(&e->end, h1, sizeof h1);
    if (other_day) {
        snprintf(out, cap, "%s %s – %s %s", d0, h0, d1, h1);
    } else if (ical_minute_of_day(&e->end) > ical_minute_of_day(&e->start)) {
        snprintf(out, cap, "%s · %s – %s", d0, h0, h1);
    } else {
        snprintf(out, cap, "%s · %s", d0, h0);
    }
}

static void showpass_cb(lv_event_t *e)
{
    (void)e;
    s_pass_shown = !s_pass_shown;
    if (s_pass_val) {
        lv_label_set_text(s_pass_val, s_pass_shown ? s_pass : "•••••••••••");
    }
}

static lv_obj_t *action(lv_obj_t *root, const char *text, bool on, lv_event_cb_t cb, void *user)
{
    lv_obj_t *b = lv_button_create(root);
    lv_obj_set_width(b, LV_PCT(100));
    lv_obj_set_style_bg_color(b, lv_color_hex(on ? OS_C_BTN : OS_C_CARD), LV_PART_MAIN);
    lv_obj_set_style_radius(b, 10, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_opa(b, on ? LV_OPA_COVER : LV_OPA_40, LV_PART_MAIN);
    if (on && cb) {
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
    } else {
        lv_obj_set_clickable(b, false);
    }
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, lv_color_hex(on ? OS_C_TEXT : OS_C_DIM), LV_PART_MAIN);
    lv_obj_center(l);
    return b;
}

static lv_obj_t *mesh_plain(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_clickable(o, false);
    return o;
}
static lv_obj_t *mesh_label(lv_obj_t *parent, const char *text, bool body)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, body ? &aether_font_26 : &aether_font_20, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(body ? OS_C_TEXT : OS_C_DIM), 0);
    return l;
}
static void mesh_preview_layout(lv_event_t *e)
{
    lv_obj_t *root = lv_event_get_target(e);
    lv_obj_t *columns = lv_event_get_user_data(e);
    lv_obj_t *info = lv_obj_get_child(columns, 0);
    lv_obj_t *actions = lv_obj_get_child(columns, 1);
    const bool wide = lv_obj_get_width(root) > lv_obj_get_height(root);
    lv_obj_set_style_pad_ver(root, wide ? 16 : 32, 0);
    lv_obj_set_flex_flow(columns, wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(info, wide ? 0 : LV_PCT(100));
    lv_obj_set_height(info, wide ? LV_PCT(100) : 0);
    lv_obj_set_flex_grow(info, 1);
    lv_obj_set_width(actions, wide ? 320 : LV_PCT(100));
    lv_obj_set_height(actions, LV_SIZE_CONTENT);
}
/* One incoming channel: its name, who can read it, and what joining does. */
static void mesh_channel_card(lv_obj_t *info, const mesh_channel_t *ch)
{
    lv_obj_t *c = lv_obj_create(info);
    lv_obj_set_size(c, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(c, 24, 0);
    lv_obj_set_style_pad_row(c, 8, 0);
    lv_obj_set_style_bg_color(c, lv_color_hex(OS_C_CARD), 0);
    lv_obj_set_style_border_width(c, 0, 0);
    lv_obj_set_scrollable(c, false);
    lv_obj_set_clickable(c, false);
    mesh_label(c, mesh_channel_effective_name(ch), true);
    const bool clear = ch->psk_len == 0 || (ch->psk_len == 1 && ch->psk[0] == 0);
    int access_id;
    if (clear) {
        access_id = T_MESH_CLEAR;
    } else if (ch->psk_len == 1) {
        access_id = T_MESH_PUBLIC;
    } else {
        access_id = T_MESH_PRIVATE;
    }
    mesh_label(c, pick(access_id), false);
    if (s_mesh_url_work.add_only) {
        bool existing = false;
        for (int j = 0; j < MESH_CHANNEL_SLOTS; j++) {
            if (s_mesh_config_current.channels[j].enabled &&
                !strcmp(s_mesh_config_current.channels[j].name, ch->name)) {
                existing = true;
            }
        }
        mesh_label(c, pick(existing ? T_MESH_UPDATE : T_MESH_SECONDARY), false);
    }
}
static int mesh_effect_text(void)
{
    if (s_mesh_url_work.add_only) {
        return T_MESH_ADD;
    }
    return s_mesh_url_work.has_lora ? T_MESH_REPLACE : T_MESH_REPLACE_CHANNELS;
}
/* What the link does, each of its channels, and its frequency. */
static void mesh_preview_info(lv_obj_t *info)
{
    lv_obj_t *explanation = mesh_label(info, pick(mesh_effect_text()), true);
    if (!s_mesh_url_work.add_only) {
        lv_obj_set_style_text_color(explanation, lv_color_hex(OS_C_WARN), 0);
    }
    for (int i = 0; i < s_mesh_url_work.channel_count; i++) {
        mesh_channel_card(info, &s_mesh_url_work.channels[i]);
    }
    if (!s_mesh_url_work.add_only && s_mesh_url_work.has_lora && s_mesh_url_work.override_freq_mhz > 0) {
        char freq[96];
        char mhz[24];
        os_fmt_mhz(mhz, sizeof mhz, (uint32_t)lroundf(s_mesh_url_work.override_freq_mhz * 1e6f), 3, 5);
        snprintf(freq, sizeof freq, "%s: %s", pick(T_MESH_FREQ), mhz);
        mesh_label(info, freq, false);
    }
    mesh_label(info, pick(T_MESH_KEY), false);
}
static const char *mesh_preview_error(bool decoded, bool ready)
{
    if (ready) {
        return "";
    }
    return decoded ? mesh_import_error(&s_mesh_url_work) : pick(T_MESH_INVALID);
}
static void mesh_preview_create(lv_obj_t *root)
{
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 32, 0);
    lv_obj_set_style_pad_row(root, 16, 0);
    lv_obj_set_scrollable(root, false);
    lv_obj_t *title = mesh_label(root, pick(T_MESH_PREVIEW), true);
    lv_obj_set_style_text_font(title, &aether_font_32, 0);
    lv_obj_t *columns = mesh_plain(root);
    lv_obj_set_size(columns, LV_PCT(100), 0);
    lv_obj_set_flex_grow(columns, 1);
    lv_obj_set_style_pad_column(columns, 32, 0);
    lv_obj_set_style_pad_row(columns, 24, 0);
    lv_obj_t *info = mesh_plain(columns);
    lv_obj_t *actions = mesh_plain(columns);
    lv_obj_set_flex_flow(info, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(info, 16, 0);
    /* LVGL scrolls only what a press lands on (or its parents), and a press
     * lands on clickable objects only: mesh_plain() and the channel cards are
     * not clickable, so without this a drag found nothing to scroll and a
     * fourth channel in landscape could never be reached. */
    lv_obj_set_clickable(info, true);
    lv_obj_set_scrollable(info, true);
    lv_obj_set_scroll_dir(info, LV_DIR_VER);
    os_corner_list_end(info, 16);
    lv_obj_set_flex_flow(actions, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(actions, 16, 0);
    mesh_config_load(&s_mesh_config_current);
    const bool decoded = mesh_url_decode(s_payload, &s_mesh_url_work);
    const bool ready = decoded && mesh_import_prepare(&s_mesh_url_work, &s_mesh_config_next);
    if (decoded) {
        mesh_preview_info(info);
    }
    lv_obj_t *join =
        action(actions, pick(decoded && !s_mesh_url_work.add_only ? T_MESH_REPLACE_ACTION : T_MESH_JOIN),
            ready, mesh_join_cb, NULL);
    lv_obj_set_height(join, OS_ROW_MIN);
    lv_obj_t *join_label = lv_obj_get_child(join, 0);
    lv_obj_set_style_text_font(join_label, &aether_font_26, 0);
    lv_obj_set_width(join_label, LV_PCT(100));
    lv_label_set_long_mode(join_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(join_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(lv_obj_get_child(join, 0), LV_PCT(100));
    lv_obj_set_style_text_align(lv_obj_get_child(join, 0), LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(lv_obj_get_child(join, 0));
    if (ready) {
        lv_obj_set_style_bg_color(
            join, lv_color_hex(decoded && !s_mesh_url_work.add_only ? 0x5a1e1e : OS_C_BLUE), 0);
    }
    lv_obj_t *copy = action(actions, pick(T_COPY), true, copy_cb, s_payload);
    lv_obj_set_height(copy, OS_ROW_MIN);
    lv_obj_set_style_text_font(lv_obj_get_child(copy, 0), &aether_font_26, 0);
    const char *error = mesh_preview_error(decoded, ready);
    s_mesh_error = mesh_label(actions, error, false);
    lv_obj_set_style_text_color(s_mesh_error, lv_color_hex(OS_C_BAD), 0);
    lv_obj_add_event_cb(root, mesh_preview_layout, LV_EVENT_SIZE_CHANGED, columns);
    lv_obj_update_layout(root);
    lv_obj_send_event(root, LV_EVENT_SIZE_CHANGED, NULL);
}

static void url_rows(lv_obj_t *c)
{
    char a[192];
    /* The host on its own line and in colour, because it is the only part
     * that says where this actually goes -- and a code cannot be read by
     * eye, so it is the only defence against one stuck over another. */
    const char *p = strstr(s_payload, "//");
    p = p ? p + 2 : s_payload;
    size_t n = strcspn(p, "/?#");
    if (n >= sizeof a) {
        n = sizeof a - 1;
    }
    memcpy(a, p, n);
    a[n] = '\0';
    lv_obj_t *hv;
    key_row(c, pick(T_HOST), a, &hv);
    lv_obj_set_style_text_color(hv, lv_color_hex(OS_C_WARN), LV_PART_MAIN);
    key_row(c, pick(T_ADDR), s_payload, NULL);
}
static void contact_rows(lv_obj_t *c)
{
    /* Read with the address book's own parser, so what this screen shows
     * is exactly what Contacts would be handed -- and a MECARD's
     * "Family,Given" reads as a name rather than as a comma. */
    vcard_t v;
    bool ok = starts(s_payload, "MECARD:") ? vcard_parse_mecard(s_payload, &v)
                                           : vcard_parse(s_payload, strlen(s_payload), &v, 1, NULL) == 1;
    if (!ok) {
        key_row(c, pick(T_RAW), s_payload, NULL);
        return;
    }
    char disp[VCARD_NAME_MAX * 2];
    vcard_display_name(&v, disp, sizeof disp);
    key_row(c, pick(T_NAME), disp, NULL);
    for (int i = 0; i < v.ntel; i++) {
        key_row(c, pick(T_NUMBER), v.tel[i].value, NULL);
    }
    for (int i = 0; i < v.nemail; i++) {
        key_row(c, pick(T_EMAIL), v.email[i].value, NULL);
    }
    if (v.org[0]) {
        key_row(c, pick(T_ORG), v.org, NULL);
    }
}
static void event_rows(lv_obj_t *c)
{
    /* Read with the calendar's own parser, so this shows exactly what the
     * editor will be handed -- UTC already in local time. */
    static ical_event_t ev;
    if (!event_of(s_payload, &ev)) {
        key_row(c, pick(T_RAW), s_payload, NULL);
        return;
    }
    key_row(c, pick(T_TITLE), ev.summary[0] ? ev.summary : "—", NULL);
    char when[160];   /* two full dates and two times, worst case */
    fmt_when(&ev, when, sizeof when);
    key_row(c, pick(T_WHEN), when, NULL);
    if (ev.location[0]) {
        key_row(c, pick(T_PLACE), ev.location, NULL);
    }
}
/* The same test Contacts applies: a card with nothing to call the person by
 * would open an editor that cannot save. */
static bool contact_named(void)
{
    vcard_t probe;
    bool named = starts(s_payload, "MECARD:")
                     ? vcard_parse_mecard(s_payload, &probe)
                     : vcard_parse(s_payload, strlen(s_payload), &probe, 1, NULL) == 1;
    if (!named) {
        return false;
    }
    char who[VCARD_NAME_MAX * 2];
    vcard_display_name(&probe, who, sizeof who);
    return who[0] != '\0';
}
static void wifi_actions(lv_obj_t *root)
{
    if (s_pass[0]) {
        action(root, pick(T_SHOW_PASS), true, showpass_cb, NULL);
        action(root, pick(T_COPY_PASS), true, copy_cb, s_pass);
    }
    char ssid[NET_SSID_MAX];
    field(s_payload, "S:", ssid, sizeof ssid);
    const bool joinable = ssid[0] != '\0' && svc_net_wifi_available();
    action(root, pick(joinable ? T_JOIN : T_JOIN_NOSSID), joinable, wifi_join_cb, NULL);
}
/* What this device can honestly do, and what it cannot with the reason
 * written on the button -- a touch screen has no hover to hide it in. */
static void kind_actions(lv_obj_t *root, kind_t k)
{
    switch (k) {
    case K_WIFI:
        wifi_actions(root);
        return;
    case K_GEO:
        action(root, pick(T_MAPS), true, maps_cb, NULL);
        action(root, pick(T_COPY), true, copy_cb, s_payload);
        return;
    case K_URL:
        action(root, pick(T_COPY), true, copy_cb, s_payload);
        action(root, pick(T_NO_BROWSER), false, NULL, NULL);
        return;
    case K_TEL:
    case K_SMS:
        action(root, pick(T_COPY), true, copy_cb, s_payload);
        action(root, pick(T_NO_PHONE), false, NULL, NULL);
        return;
    case K_CONTACT:
        action(root, pick(T_SAVE_CONTACT), contact_named(), contact_cb, NULL);
        break;
    case K_EVENT: {
        static ical_event_t probe;
        action(root, pick(T_SAVE_EVENT), event_of(s_payload, &probe), event_cb, NULL);
        break;
    }
    default:
        break;
    }
    action(root, pick(T_COPY), true, copy_cb, s_payload);
    action(root, pick(T_NOTE), true, note_cb, NULL);
}
static void on_create(lv_obj_t *root)
{
    os_input_hide();
    if (classify(s_payload) == K_MESH || mesh_url_decode(s_payload, &s_mesh_url_work)) {
        mesh_preview_create(root);
        return;
    }
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 8, LV_PART_MAIN);
    /* os_core hands out NON-scrollable roots -- make_view_root() removes the
     * flag -- so a screen that lays itself out on one directly simply loses
     * whatever does not fit. This one grew a join button and a warning under
     * it, and in landscape there are 568 pixels of height for all of it.
     *
     * The very same two lines are in settings_detail_root(), under the very
     * same note. Two screens have now hit it; the third will too. */
    lv_obj_set_scrollable(root, true);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);

    kind_t k = classify(s_payload);

    lv_obj_t *badge = lv_label_create(root);
    lv_label_set_text(badge, pick(KIND[k]));
    lv_obj_set_style_bg_color(
        badge, lv_color_hex(k == K_UNKNOWN ? OS_C_WARN_DIM : OS_C_BLUE_DIM), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(badge, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_text_color(badge, lv_color_hex(k == K_UNKNOWN ? OS_C_WARN : OS_C_LINK), LV_PART_MAIN);
    lv_obj_set_style_radius(badge, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(badge, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(badge, 4, LV_PART_MAIN);

    lv_obj_t *c = card_of(root);
    s_pass_val = NULL;
    s_pass[0] = '\0';
    s_pass_shown = false;

    char a[192];
    char b[192];
    switch (k) {
    case K_WIFI:
        field(s_payload, "S:", a, sizeof a);
        key_row(c, pick(T_NAME), a, NULL);
        field(s_payload, "T:", b, sizeof b);
        key_row(c, pick(T_SECURITY), b[0] ? b : "—", NULL);
        field(s_payload, "P:", s_pass, sizeof s_pass);
        if (s_pass[0]) {
            key_row(c, pick(T_PASSWORD), "•••••••••••", &s_pass_val);
        }
        break;
    case K_GEO: {
        double lat = 0;
        double lon = 0;
        sscanf(s_payload + 4, "%lf,%lf", &lat, &lon);
        snprintf(a, sizeof a, "%.6f", lat);
        key_row(c, pick(T_LAT), a, NULL);
        snprintf(b, sizeof b, "%.6f", lon);
        key_row(c, pick(T_LON), b, NULL);
        break;
    }
    case K_URL:
        url_rows(c);
        break;
    case K_TEL:
    case K_SMS:
        /* Past the scheme: "tel:", "sms:" or "smsto:" (classify() matched one). */
        key_row(c, pick(T_NUMBER), strchr(s_payload, ':') + 1, NULL);
        break;
    case K_CONTACT:
        contact_rows(c);
        break;
    case K_EVENT:
        event_rows(c);
        break;
    default:
        key_row(c, pick(T_RAW), s_payload, NULL);
        break;
    }

    kind_actions(root, k);

    lv_obj_t *note = lv_label_create(root);
    lv_label_set_text(note, pick(T_NOTHING_RAN));
    lv_label_set_long_mode(note, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(note, LV_PCT(100));
    lv_obj_set_style_text_color(note, lv_color_hex(OS_C_FAINT), LV_PART_MAIN);
    lv_obj_set_style_pad_top(note, 10, LV_PART_MAIN);
}

static void on_destroy(void)
{
    free(s_payload);
    s_payload = NULL;
    s_mesh_error = NULL;
    s_mesh_applied = NULL;
    s_pass_val = NULL;
    memset(s_pass, 0, sizeof s_pass);
}

void os_codeinfo_show_mesh(const char *payload, void (*applied)(void))
{
    if (!payload) {
        return;
    }
    char *copy = strdup(payload);
    if (!copy) {
        return;
    }
    free(s_payload);
    s_payload = copy;
    s_mesh_applied = applied;
    s_mesh_error = NULL;
    const os_view_t v = {.on_create = on_create, .on_destroy = on_destroy};
    os_view_push(&v);
}

void os_codeinfo_show(const char *payload)
{
    os_codeinfo_show_mesh(payload, NULL);
}
