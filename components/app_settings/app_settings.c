/*
 * Settings — an iOS-style list of sections; tapping a row pushes a detail view
 * (os_view_push). This app owns its strings (the OS only supplies the language).
 */
#include "aether_font.h"
#include "app_settings.h"

#include "settings_internal.h"

#include <stdint.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <dirent.h>
#include <unistd.h>
#include <sys/stat.h>
#include <time.h>

#include "aether_icons.h"
#include "app_launcher.h"
#include "board.h"
#include "esp_system.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "os_core.h"
#include "os_i18n.h"
#include "os_magcal.h"
#include "app_contacts.h"
#include "os_haptic.h"
#include "esp_app_desc.h"
#include "esp_timer.h"
#include "os_storage.h"
#include "os_store.h"
#include "svc_calendar.h"
#include "os_input.h"
#include "os_kbdled.h"
#include "os_audio.h"
#include "os_lock.h"
#include "os_modal.h"
#include "os_notify.h"
#include "os_power.h"
#include "os_setup.h"
#include "os_time.h"
#include "os_ui.h"
#include "svc_adsb.h"
#include "svc_gnss.h"
#include "svc_vendor.h"
#include "svc_net.h"
#include "svc_scan.h"
#include "vendor_db.h"
#include "svc_tiles.h"

#include "app_settings_i18n_T.inc"


/* Detail-only strings for the new Date & time / Battery / Reset screens. */
#include "app_settings_i18n_D.inc"

const char *settings_d(int id)
{
    const char *s = D_STR[os_i18n_lang()][id];
    return s ? s : D_STR[OS_LANG_EN][id];
}
static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}
static const char *settings_name(void) { return T(T_NAME); }

static const int ROT_VALUES[] = {0, 90};
#define ROT_COUNT ((int)(sizeof(ROT_VALUES) / sizeof(ROT_VALUES[0])))

static const uint32_t HOME_SWATCHES[] = {
    0x0e1116, 0x161b22, 0x14243a, 0x1a1030, 0x0d1f1a, 0x2a1420,
};
#define SWATCH_COUNT ((int)(sizeof(HOME_SWATCHES) / sizeof(HOME_SWATCHES[0])))

/* --- shared layout helpers --- */

lv_obj_t *settings_card(lv_obj_t *root)
{
    lv_obj_t *c = lv_obj_create(root);
    lv_obj_set_width(c, LV_PCT(100));
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    /* §7's `caption` as the card's baseline, so a VALUE grows with its row
     * without ten dropdowns each being told. The labels above pin `body`
     * explicitly and keep it; anything that does not — a dropdown's text, its
     * open list — is a value, and a value reads one step down from its label.
     *
     * On the card rather than at each settings_dropdown() because there are
     * ten of those and this is a font, not geometry. */
    lv_obj_set_style_text_font(c, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_bg_color(c, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_border_width(c, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(c, 14, LV_PART_MAIN);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(c, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(c, 4, LV_PART_MAIN);
    lv_obj_set_style_pad_row(c, 2, LV_PART_MAIN);
    lv_obj_set_scrollable(c, false);
    return c;
}

/* A control that does not fit beside its label: the label on one line, the
 * control full-width under it, and room for a sentence saying what it does.
 *
 * "GPS + GLONASS + BeiDou" in a 170 px dropdown was cut off, and widening it
 * only moves the problem to whichever language has the longest label — German's
 * "Konstellationen" is half again as long as "Constelaciones". Stacking fits
 * every language because nothing has to share the line. */
lv_obj_t *settings_stacked(lv_obj_t *card, const char *label)
{
    lv_obj_t *r = lv_obj_create(card);
    lv_obj_set_width(r, LV_PCT(100));
    lv_obj_set_height(r, LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(r, OS_ROW_MIN, LV_PART_MAIN);   /* §2's floor */
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(r, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(r, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(r, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(r, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(r, false);
    lv_obj_t *l = lv_label_create(r);
    lv_label_set_text(l, label);
    lv_obj_set_style_text_font(l, &aether_font_26, LV_PART_MAIN);   /* §7: body */
    lv_obj_set_style_text_color(l, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    return r;
}

/* The sentence under a control, saying what it is for. */
void settings_hint(lv_obj_t *parent, const char *text)
{
    lv_obj_t *h = lv_label_create(parent);
    lv_label_set_text(h, text);
    lv_label_set_long_mode(h, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(h, LV_PCT(100));
    lv_obj_set_style_text_font(h, &aether_font_20, LV_PART_MAIN);   /* §7: caption */
    lv_obj_set_style_text_color(h, lv_color_hex(0x7d8590), LV_PART_MAIN);
}

lv_obj_t *settings_row(lv_obj_t *card, const char *label)
{
    lv_obj_t *r = lv_obj_create(card);
    lv_obj_set_width(r, LV_PCT(100));
    lv_obj_set_height(r, LV_SIZE_CONTENT);
    lv_obj_set_height(r, OS_ROW_MIN);   /* §2's floor -- a HEIGHT, see os_metrics.h */
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(r, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(r, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(r, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(r, false);
    lv_obj_t *l = lv_label_create(r);
    lv_label_set_text(l, label);
    /* §7's `body`, the same as the top-level list. Two type scales inside one
     * app is the inconsistency this whole exercise is about. */
    lv_obj_set_style_text_font(l, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    return r;
}

lv_obj_t *settings_detail_root(lv_obj_t *root)
{
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 8, LV_PART_MAIN);
    /* os_core hands out non-scrollable roots, so set_scroll_dir alone did
     * nothing -- in portrait the content happened to fit and nobody noticed. */
    lv_obj_set_scrollable(root, true);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);
    return settings_card(root);
}

static void join_labels(char *dst, size_t cap, const char *const *items, int n)
{
    dst[0] = '\0';
    for (int i = 0; i < n; i++) {
        strlcat(dst, items[i], cap);
        if (i + 1 < n) strlcat(dst, "\n", cap);
    }
}

/* --- control callbacks --- */

static void brightness_cb(lv_event_t *e)
{
    os_power_set_brightness((int)lv_slider_get_value(lv_event_get_target(e)));
}
static void timeout_cb(lv_event_t *e)
{
    uint32_t sel = lv_dropdown_get_selected(lv_event_get_target(e));
    if ((int)sel < OS_POWER_TIMEOUT_COUNT) os_power_set_screen_timeout(OS_POWER_TIMEOUTS[sel]);
}
static void rotation_cb(lv_event_t *e)
{
    uint32_t sel = lv_dropdown_get_selected(lv_event_get_target(e));
    if ((int)sel < ROT_COUNT) os_ui_set_rotation_mode(ROT_VALUES[sel]);
}
static void language_cb(lv_event_t *e)
{
    uint32_t sel = lv_dropdown_get_selected(lv_event_get_target(e));
    /* os_i18n cannot reach the board, so the reboot is ours: through the
     * board, which power-cycles the boards that need it. */
    if ((os_lang_t)sel != os_i18n_lang() && os_i18n_set_lang((os_lang_t)sel)) {
        board_sd_unmount();
        board_restart();
    }
}
static void swatch_cb(lv_event_t *e)
{
    lv_obj_t *dot = lv_event_get_target(e);
    uint32_t chosen = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    app_launcher_set_bg(chosen);

    /* The ring was only drawn when the screen was built, so tapping a swatch
     * changed nothing visible and the control read as dead. Move it now. */
    lv_obj_t *row = lv_obj_get_parent(dot);
    for (uint32_t i = 0; i < lv_obj_get_child_count(row); i++) {
        lv_obj_t *d = lv_obj_get_child(row, i);
        lv_obj_set_style_border_width(d, d == dot ? 2 : 0, LV_PART_MAIN);
    }
}

/* --- detail views --- */

/* ----------------------------------------------------------- mirroring
 *
 * Every tile and slider in the control centre has a twin on some Settings
 * screen, and the shade opens OVER that screen. So changing brightness, the
 * ringer, rotation lock, GPS or a background service from the shade would
 * leave the widget underneath showing the previous value: two controls
 * disagreeing about one setting, with the stale one looking authoritative.
 *
 * A screen registers what it mirrors and one timer puts them right. Writing is
 * untouched — this only ever reads the truth and moves the widget to match.
 */

typedef struct {
    lv_obj_t     *obj;
    mirror_kind_t kind;
    int         (*read)(void);   /* the truth: 0/1, a slider value, or an index */
    const char *(*read_text)(void);   /* ...or a line of text, for MIRROR_TEXT */
} mirror_t;

/* The settings LIST is now the biggest user: every row with a status line
 * follows a reader, and there are six of those beside the airplane switch.
 * Ten was chosen when only one screen at a time had a handful of controls, and
 * going over it drops the extras in silence. */
#define MIRROR_MAX 24
static mirror_t    s_mirror[MIRROR_MAX];
static int         s_mirror_n;
static lv_timer_t *s_mirror_timer;
static mirror_t    s_root_mirror[MIRROR_MAX];
static int         s_root_mirror_n;

static void mirror_apply(lv_timer_t *t)
{
    (void)t;
    for (int i = 0; i < s_mirror_n; i++) {
        lv_obj_t *o = s_mirror[i].obj;
        if (!o) continue;
        /* Never argue with a finger. A slider being dragged, or a dropdown with
         * its list open, is the user mid-decision. */
        if (lv_obj_has_state(o, LV_STATE_PRESSED)) continue;

        if (s_mirror[i].kind == MIRROR_TEXT) {
            /* THE ONE ON THE SETTINGS LIST ITSELF. "Ethernet", "Wi-Fi", "Sin
             * conexión" was written once when the list was built and never
             * again, so plugging a cable in while looking at it changed nothing
             * -- on the one screen whose whole job is to summarise. */
            const char *want = s_mirror[i].read_text ? s_mirror[i].read_text() : NULL;
            if (want == NULL) continue;
            const char *cur = lv_label_get_text(o);
            if (cur == NULL || strcmp(cur, want) != 0) lv_label_set_text(o, want);
            continue;
        }

        int v = s_mirror[i].read();
        switch (s_mirror[i].kind) {
        case MIRROR_SWITCH:
            /* add/remove_state emits no VALUE_CHANGED, so this cannot loop back
             * into the handler that writes the setting. */
            if (v) lv_obj_add_state(o, LV_STATE_CHECKED);
            else   lv_obj_remove_state(o, LV_STATE_CHECKED);
            break;
        case MIRROR_SLIDER:
            if (lv_slider_get_value(o) != v) lv_slider_set_value(o, v, LV_ANIM_OFF);
            break;
        case MIRROR_DROPDOWN:
            if (lv_dropdown_is_open(o)) continue;
            if ((int)lv_dropdown_get_selected(o) != v)
                lv_dropdown_set_selected(o, (uint32_t)v);
            break;
        case MIRROR_TEXT:
            break;                     /* handled above, before read() */
        }
    }
}

static void mirror_gone(lv_event_t *e)
{
    (void)e;
    if (s_mirror_timer) { lv_timer_delete(s_mirror_timer); s_mirror_timer = NULL; }
    s_mirror_n = 0;
}

/* Call once per detail screen, after its widgets exist. `parent` is the screen
 * whose deletion tears the mirroring down. */
void settings_mirror_start(lv_obj_t *parent)
{
    if (s_mirror_n == 0) return;
    if (s_mirror_timer) {
        lv_timer_delete(s_mirror_timer);
        s_mirror_timer = NULL;
    }
    mirror_apply(NULL);                    /* right from the first frame */
    s_mirror_timer = lv_timer_create(mirror_apply, 400, NULL);
    lv_obj_add_event_cb(parent, mirror_gone, LV_EVENT_DELETE, NULL);
}

void settings_mirror_add(lv_obj_t *obj, mirror_kind_t kind, int (*read)(void))
{
    if (s_mirror_n >= MIRROR_MAX) return;
    s_mirror[s_mirror_n++] = (mirror_t){obj, kind, read, NULL};
}

void settings_mirror_add_text(lv_obj_t *label, const char *(*read)(void))
{
    if (s_mirror_n >= MIRROR_MAX) return;
    s_mirror[s_mirror_n++] = (mirror_t){label, MIRROR_TEXT, NULL, read};
}

/* Readers. Each returns what the widget should be showing right now. */

/* Readers the connections screens mirror against. They live here with the rest
 * of the table because settings_radios.c is the only other caller. */
int settings_rd_rid(void)  { return os_radio_on(OS_RADIO_RID); }
int settings_rd_wifi(void) { return os_radio_on(OS_RADIO_WIFI); }
int settings_rd_bt(void)   { return os_radio_on(OS_RADIO_BT); }
int settings_rd_mesh(void) { return os_radio_on(OS_RADIO_MESH); }
int settings_rd_air(void)  { return os_airplane(); }
int settings_rd_trk(void)  { return os_svc_enabled(OS_SVC_TRACKERS, OS_SVC_TRACKERS_DFLT); }

static int rd_bright(void) { return os_power_brightness(); }
static int rd_volume(void) { return os_audio_volume(); }
/* THE MENU'S POSITION, NOT THE ENUMERATION'S VALUE. The four modes are stored
 * in the order they were invented and read in the order a person would want
 * them -- loudest to nothing -- so everything that puts them on screen goes
 * through os_ringer_rank(). Doing it any other way is how a dropdown ends up
 * showing "Vibración" for a device that is set to sound only. */
static int rd_ringer(void) { return os_ringer_rank(os_audio_ringer()); }
static int rd_gps(void)    { return svc_gnss_enabled(); }

static void display_detail(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root);

    lv_obj_t *br = settings_row(c, T(T_BRIGHTNESS));
    lv_obj_t *slider = lv_slider_create(br);
    lv_obj_set_width(slider, 150);
    /* Include the default knob overhang and its pressed-state growth. */
    lv_obj_set_style_margin_hor(slider, 16, LV_PART_MAIN);
    lv_slider_set_range(slider, 5, 100);
    lv_slider_set_value(slider, os_power_brightness(), LV_ANIM_OFF);
    lv_obj_add_event_cb(slider, brightness_cb, LV_EVENT_VALUE_CHANGED, NULL);
    settings_mirror_add(slider, MIRROR_SLIDER, rd_bright);

    lv_obj_t *to = settings_row(c, T(T_SCREEN_OFF));
    lv_obj_t *dd = settings_dropdown(to, 130);
    char opts[128];
    join_labels(opts, sizeof(opts), OS_POWER_TIMEOUT_LABELS, OS_POWER_TIMEOUT_COUNT);
    settings_dropdown_options(dd, opts);
    for (int i = 0; i < OS_POWER_TIMEOUT_COUNT; i++) {
        if (OS_POWER_TIMEOUTS[i] == os_power_screen_timeout()) { lv_dropdown_set_selected(dd, i); break; }
    }
    lv_obj_add_event_cb(dd, timeout_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *ro = settings_row(c, T(T_ROTATION));
    lv_obj_t *rot = settings_dropdown(ro, 130);
    char ropts[96];
    snprintf(ropts, sizeof(ropts), "%s (0°)\n%s (90°)",
             T(T_ROT_PORTRAIT), T(T_ROT_LANDSCAPE));
    settings_dropdown_options(rot, ropts);
    const int current_rotation = os_ui_rotation_mode();
    const uint32_t selected_rotation =
        (current_rotation == 90 || current_rotation == 270) ? 1 : 0;
    lv_dropdown_set_selected(rot, selected_rotation);
    lv_obj_add_event_cb(rot, rotation_cb, LV_EVENT_VALUE_CHANGED, NULL);

    /* No rotation-lock switch: with fixed angles there is nothing to lock
     * against. The dropdown above IS the setting. */

    settings_mirror_start(c);
}

/* The home order is the only thing on this device laid out by dragging, and a
 * drag that lands somewhere unintended has no undo. This is that undo. */
static lv_obj_t *s_home_reset_hint;

static void home_reset_cb(lv_event_t *e)
{
    (void)e;
    app_launcher_reset_order();
    if (s_home_reset_hint) {
        lv_label_set_text(s_home_reset_hint, T(T_HOME_RESET_DONE));
        lv_obj_set_style_text_color(s_home_reset_hint, lv_color_hex(0x2f9e44),
                                    LV_PART_MAIN);
    }
}

static void home_reset_hint_gone(lv_event_t *e)
{
    (void)e;
    s_home_reset_hint = NULL;
}

static void home_detail(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root);

    /* NOT settings_row(). That helper is a fixed-height row with the label and
     * one control side by side, which is right for a switch or a dropdown and
     * wrong for a 464 px strip of swatches: the label and the circles simply
     * overlapped, and so did the reset row and its confirmation. Anything wider
     * than a dropdown needs its caption on its own line. */
    lv_obj_t *cap = lv_label_create(c);
    lv_label_set_text(cap, T(T_HOME_BG));
    lv_obj_set_style_text_font(cap, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_color(cap, lv_color_hex(0xe6edf3), LV_PART_MAIN);

    lv_obj_t *sw = lv_obj_create(c);
    lv_obj_set_size(sw, LV_PCT(100), OS_TOUCH_FLOOR);
    lv_obj_set_style_bg_opa(sw, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(sw, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(sw, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(sw, LV_FLEX_FLOW_ROW);
    /* Spread across the width instead of a fixed gap, so the strip fits
     * whatever the orientation gives it. */
    lv_obj_set_flex_align(sw, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(sw, false);

    /* Read it fresh every time this screen is built, so returning here shows
     * the colour actually in force rather than whatever was picked first. */
    uint32_t cur = app_launcher_bg();
    for (int i = 0; i < SWATCH_COUNT; i++) {
        lv_obj_t *dot = lv_obj_create(sw);
        /* 64, not 28. These are the control, so §2's "padding first" applies:
         * make the drawing big rather than reaching for ext_click_area, which
         * at this spacing would have neighbours stealing each other's taps. */
        lv_obj_set_size(dot, 64, 64);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_bg_color(dot, lv_color_hex(HOME_SWATCHES[i]), LV_PART_MAIN);
        lv_obj_set_style_border_color(dot, lv_color_hex(0x58a6ff), LV_PART_MAIN);
        lv_obj_set_style_border_width(dot, HOME_SWATCHES[i] == cur ? 3 : 0, LV_PART_MAIN);
        lv_obj_set_scrollable(dot, false);
        lv_obj_add_event_cb(dot, swatch_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)HOME_SWATCHES[i]);
    }

    /* A button rather than a row: this one does something the moment it is
     * touched, and a row that looks like a label with a value is the wrong
     * shape for that. */
    lv_obj_t *rb = lv_button_create(c);
    lv_obj_set_size(rb, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_bg_color(rb, lv_color_hex(0x21262d), LV_PART_MAIN);
    lv_obj_set_style_radius(rb, 14, LV_PART_MAIN);
    lv_obj_add_event_cb(rb, home_reset_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *rl = lv_label_create(rb);
    lv_label_set_text(rl, T(T_HOME_RESET));
    lv_obj_set_style_text_font(rl, &aether_font_26, LV_PART_MAIN);
    lv_obj_center(rl);

    /* Under the button, on its own line: beside it, the confirmation ran
     * straight through the label. */
    s_home_reset_hint = lv_label_create(c);
    lv_obj_set_width(s_home_reset_hint, LV_PCT(100));
    lv_label_set_long_mode(s_home_reset_hint, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(s_home_reset_hint, &aether_font_20, LV_PART_MAIN);
    lv_label_set_text(s_home_reset_hint, "");
    lv_obj_add_event_cb(s_home_reset_hint, home_reset_hint_gone, LV_EVENT_DELETE, NULL);
}

static const int BANNER_SECS[] = {0, 3, 5, 8, 15};
#define BANNER_OPTS ((int)(sizeof(BANNER_SECS) / sizeof(BANNER_SECS[0])))

static void banner_cb(lv_event_t *e)
{
    uint32_t sel = lv_dropdown_get_selected(lv_event_get_target(e));
    if ((int)sel < BANNER_OPTS) os_notify_set_banner_seconds(BANNER_SECS[sel]);
}

/* The app id is the user data — it is a string literal owned by the app's own
 * static descriptor, so it outlives this screen without being copied. */
static void mute_cb(lv_event_t *e)
{
    const char *app_id = (const char *)lv_event_get_user_data(e);
    os_notify_set_app_muted(app_id,
        lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
}

static void notifs_detail(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root);
    lv_obj_t *r = settings_row(c, T(T_BANNER));

    lv_obj_t *dd = settings_dropdown(r, 150);
    /* "Off" first, then durations. Zero seconds is a real choice -- some people
     * want the shade and nothing popping over their work. */
    settings_dropdown_options(dd, T(T_BANNER_OFF));

    int cur = os_notify_banner_seconds();
    for (int i = 0; i < BANNER_OPTS; i++) {
        if (i > 0) {
            char o[16];
            snprintf(o, sizeof(o), "%d s", BANNER_SECS[i]);
            lv_dropdown_add_option(dd, o, (uint32_t)i);
        }
        if (BANNER_SECS[i] == cur) lv_dropdown_set_selected(dd, (uint32_t)i);
    }
    lv_obj_add_event_cb(dd, banner_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *help = lv_label_create(c);
    lv_label_set_text(help, T(T_BANNER_HELP));
    lv_label_set_long_mode(help, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(help, LV_PCT(100));
    lv_obj_set_style_text_color(help, lv_color_hex(0x7d8590), LV_PART_MAIN);

    /* Per app, and only the apps that can actually raise one. Listing all
     * twenty-odd would bury the four that matter under switches that do
     * nothing, and a control that cannot affect anything is a decoy. */
    lv_obj_t *hdr = lv_label_create(c);
    lv_label_set_text(hdr, T(T_MUTE_APPS));
    lv_obj_set_style_text_color(hdr, lv_color_hex(0x8a949e), LV_PART_MAIN);
    lv_obj_set_style_pad_top(hdr, 18, LV_PART_MAIN);

    int shown = 0;
    for (int i = 0; i < os_app_count(); i++) {
        const os_app_t *a = os_app_at(i);
        if (a == NULL || !a->notifies) continue;
        lv_obj_t *row = settings_row(c, a->name ? a->name() : a->id);
        lv_obj_t *sw = lv_switch_create(row);
        /* CHECKED means silenced, which is the way round the heading reads.
         * The other way round — a switch that is on for "notifications
         * allowed" — inverts under a heading that says "silence", and
         * somebody would mute the lot trying to unmute one. */
        if (os_notify_app_muted(a->id)) lv_obj_add_state(sw, LV_STATE_CHECKED);
        lv_obj_add_event_cb(sw, mute_cb, LV_EVENT_VALUE_CHANGED, (void *)a->id);
        shown++;
    }
    if (shown == 0) {
        lv_obj_t *n = lv_label_create(c);
        lv_label_set_text(n, T(T_MUTE_NONE));
        lv_obj_set_style_text_color(n, lv_color_hex(0x7d8590), LV_PART_MAIN);
    }

    lv_obj_t *mn = lv_label_create(c);
    lv_label_set_text(mn, T(T_MUTE_NOTE));
    lv_label_set_long_mode(mn, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(mn, LV_PCT(100));
    lv_obj_set_style_text_color(mn, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_set_style_pad_top(mn, 8, LV_PART_MAIN);
}

static void language_detail(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root);
    lv_obj_t *r = settings_row(c, T(T_LANGUAGE));
    lv_obj_t *lang = settings_dropdown(r, 150);
    char lopts[128];
    join_labels(lopts, sizeof(lopts), OS_LANG_LABELS, OS_LANG_COUNT);
    settings_dropdown_options(lang, lopts);
    lv_dropdown_set_selected(lang, (uint32_t)os_i18n_lang());
    lv_obj_add_event_cb(lang, language_cb, LV_EVENT_VALUE_CHANGED, NULL);
}

/* Keep an opened dropdown list inside the screen. Deferred: LV_EVENT_READY
 * fires near the TOP of lv_dropdown_open(), before the list has been sized or
 * positioned, so measuring there measures nothing. By the time the async runs
 * the list is laid out and can be corrected. */
static void dd_fit_cb(void *p)
{
    lv_obj_t *list = (lv_obj_t *)p;
    if (list == NULL || !lv_obj_is_in_widget_tree(list)) return;

    lv_obj_update_layout(list);
    const int32_t sw = lv_display_get_horizontal_resolution(NULL);
    const int32_t margin = 8;

    int32_t w = lv_obj_get_width(list);
    if (w > sw - 2 * margin) {
        w = sw - 2 * margin;
        lv_obj_set_width(list, w);
        lv_obj_update_layout(list);
    }
    int32_t x = lv_obj_get_x(list);
    if (x + w > sw - margin) x = sw - margin - w;
    if (x < margin) x = margin;
    lv_obj_set_x(list, x);
}

static void dd_ready_cb(lv_event_t *e)
{
    lv_async_call(dd_fit_cb, lv_dropdown_get_list(lv_event_get_target(e)));
}

lv_obj_t *settings_dropdown(lv_obj_t *parent, int32_t width)
{
    lv_obj_t *dd = lv_dropdown_create(parent);
    /* A floor, not the answer: settings_dropdown_options() widens it to fit
     * whatever it is given. A dropdown that is never given options keeps
     * this. */
    lv_obj_set_width(dd, width);
    lv_obj_add_event_cb(dd, dd_ready_cb, LV_EVENT_READY, NULL);
    return dd;
}

/* THE ARROW AND THE TEXT SHARE A RIGHT EDGE, so the box must fit the text.
 *
 * lv_dropdown draws its symbol at `coords.x2 - pad_right` and its text out to
 * exactly the same x -- lv_dropdown.c, draw_main(). They are not laid out
 * against each other at all, so the arrow always sits on top of the last
 * glyphs of a value too long for the box, and increasing pad_right moves BOTH
 * inward and separates nothing. Reported as "Automático" and "31/12/2026"
 * with a chevron through their tails.
 *
 * There is no ellipsis to turn on and no reserved space to ask for, so the
 * only honest fix is a box wide enough for its own contents. Measured rather
 * than guessed, which is also what makes it survive a language change -- the
 * objection that made the previous fixed widths wrong. */
void settings_dropdown_options(lv_obj_t *dd, const char *opts)
{
    lv_dropdown_set_options(dd, opts);
    if (opts == NULL) return;

    /* MEASURED WITH A THROWAWAY LABEL, not with lv_text_get_width(): that one
     * lives in lv_text_private.h, and reaching into LVGL's internals to lay
     * out a settings screen is a dependency nobody would expect to have. A
     * label parented to the dropdown inherits the same face this widget will
     * draw with, which is the property that has to match. */
    lv_obj_t *probe = lv_label_create(lv_obj_get_parent(dd));
    lv_obj_set_hidden(probe, true);
    lv_obj_set_width(probe, LV_SIZE_CONTENT);

    int32_t widest = 0;
    const char *p = opts;
    while (*p) {
        const char *nl = strchr(p, '\n');
        const size_t len = nl ? (size_t)(nl - p) : strlen(p);
        char one[96];
        size_t n = len < sizeof one - 1 ? len : sizeof one - 1;
        memcpy(one, p, n);
        one[n] = '\0';
        lv_label_set_text(probe, one);
        lv_obj_update_layout(probe);
        const int32_t w = lv_obj_get_width(probe);
        if (w > widest) widest = w;
        if (!nl) break;
        p = nl + 1;
    }

    /* The arrow, measured the same way and in the same face. */
    lv_label_set_text(probe, LV_SYMBOL_DOWN);
    lv_obj_update_layout(probe);
    const int32_t arrow = lv_obj_get_width(probe);
    lv_obj_delete(probe);

    const int32_t pad = lv_obj_get_style_pad_left(dd, LV_PART_MAIN)
                      + lv_obj_get_style_pad_right(dd, LV_PART_MAIN);
    int32_t want = widest + arrow + 12 + pad;

    /* Never past half the screen: beyond that the row's label has nowhere to
     * go, and a value that long belongs on its own line. */
    const int32_t cap = lv_display_get_horizontal_resolution(NULL) / 2;
    if (want > cap) want = cap;
    if (want > lv_obj_get_width(dd)) lv_obj_set_width(dd, want);
}

lv_obj_t *settings_value_row(lv_obj_t *c, const char *k, const char *v)
{
    lv_obj_t *r = settings_row(c, k);
    lv_obj_t *val = lv_label_create(r);
    lv_label_set_text(val, v);
    lv_obj_set_style_text_color(val, lv_color_hex(0x7d8590), LV_PART_MAIN);
    return val;
}

void settings_info_row(lv_obj_t *c, const char *k, const char *v)
{
    (void)settings_value_row(c, k, v);
}
static lv_obj_t *s_name_ta;

static void name_save_cb(lv_event_t *e)
{
    if (!s_name_ta) return;
    const char *n = lv_textarea_get_text(s_name_ta);
    if (!n || !n[0]) return;
    os_setup_set_device_name(n);
    /* Confirm on the button itself: it is where the eye already is, and it
     * avoids a hint label three sections away from the field. */
    lv_obj_t *btn = lv_event_get_target(e);
    lv_obj_t *lbl = lv_obj_get_child(btn, 0);
    if (lbl) lv_label_set_text(lbl, T(T_PIN_OK));
}

/* Editing the name lives in About: it is this device's identity, next to the
 * model and the firmware, and it is also the network hostname. */
static void about_detail(lv_obj_t *root)
{
    const board_info_t *bi = board_info();
    lv_obj_t *c = settings_detail_root(root);
    char line[48];

    lv_obj_t *nr = settings_row(c, T(T_DEVNAME));
    s_name_ta = lv_textarea_create(nr);
    lv_obj_set_width(s_name_ta, 180);
    lv_textarea_set_one_line(s_name_ta, true);
    lv_textarea_set_max_length(s_name_ta, 24);
    lv_textarea_set_text(s_name_ta, os_setup_device_name());
    os_input_bind(s_name_ta);
    os_input_set_autocap(s_name_ta, true);

    lv_obj_t *sv = lv_button_create(c);
    lv_obj_set_width(sv, LV_PCT(100));
    lv_obj_add_event_cb(sv, name_save_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *sl = lv_label_create(sv);
    lv_label_set_text(sl, T(T_SAVE));
    lv_obj_center(sl);

    lv_obj_t *hn = lv_label_create(c);
    lv_label_set_text(hn, T(T_DEVNAME_HELP));
    lv_label_set_long_mode(hn, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(hn, LV_PCT(100));
    lv_obj_set_style_text_color(hn, lv_color_hex(0x7d8590), LV_PART_MAIN);

    settings_info_row(c, T(T_MODEL), bi->model);
    snprintf(line, sizeof(line), "%dx%d", bi->screen_w, bi->screen_h);
    settings_info_row(c, T(T_SCREENRES), line);
    /* THE BUILD, NOT A PHASE NUMBER SOMEBODY TYPED. "Aether (Phase 1)" was
     * hardcoded when there was a phase 1 and never touched again -- it read
     * as the firmware's version and was a fact about 2025.
     *
     * esp_app_get_description() carries what the build system actually
     * stamped: with no PROJECT_VER set, ESP-IDF fills it from git describe,
     * so this is the commit the running image came from. The date beside it
     * is the one question a version string cannot answer on its own -- "is
     * this the one I just flashed?"
     *
     * The microSD row went with it: "mounted" duplicated the card's own
     * section, which says the same thing with the space it is using. */
    const esp_app_desc_t *app = esp_app_get_description();
    if (app != NULL) {
        char fw[80];
        snprintf(fw, sizeof fw, "%s  \xC2\xB7  %s", app->version, app->date);
        settings_info_row(c, T(T_FIRMWARE), fw);
    }

    /* WHAT DID NOT COME UP, where a person can see it.
     *
     * board_init() does not halt the device when a peripheral fails, so
     * without this row the only trace of a dead chip is a line on a serial
     * console nobody has attached. "Booting degraded" is only useful if the
     * device says which part is degraded. Absent, not blank, when all is well:
     * an empty row invites the question it cannot answer. */
    const char *missing = board_degraded();
    if (missing != NULL) {
        lv_obj_t *r = settings_row(c, T(T_HW_MISSING));
        lv_obj_t *val = lv_label_create(r);
        lv_label_set_text(val, missing);
        lv_label_set_long_mode(val, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_style_text_color(val, lv_color_hex(0xe5484d), LV_PART_MAIN);
    }
}

#define PIN_LEN 6

static lv_obj_t *s_pin_ta;
static lv_obj_t *s_pin_hint;

static void set_hint(int str_id, uint32_t color)
{
    if (!s_pin_hint) return;
    lv_label_set_text(s_pin_hint, T(str_id));
    lv_obj_set_style_text_color(s_pin_hint, lv_color_hex(color), LV_PART_MAIN);
}

static lv_obj_t *s_unlock_ta;
static lv_obj_t *s_lock_sw;

static void unlock_dismiss(void)
{
    os_modal_close();
    s_unlock_ta = NULL;
}

static void unlock_cancel_cb(lv_event_t *e)
{
    (void)e;
    if (s_lock_sw) lv_obj_add_state(s_lock_sw, LV_STATE_CHECKED);  /* stays on */
    unlock_dismiss();
}

static void unlock_ok_cb(lv_event_t *e)
{
    (void)e;
    if (!s_unlock_ta) return;
    if (!os_lock_check_pin(lv_textarea_get_text(s_unlock_ta))) {
        set_hint(T_PIN_BAD, 0xe5484d);
        lv_textarea_set_text(s_unlock_ta, "");
        return;
    }
    os_lock_set_pin("");
    if (s_pin_ta) lv_textarea_set_text(s_pin_ta, "");
    unlock_dismiss();
}

/* Clearing the PIN asks for it first. Otherwise anyone holding the unlocked
 * device can simply remove it, which makes it decorative. The lock screen
 * itself is not switchable — only the PIN is. */
static void ask_pin_to_clear(lv_obj_t *parent)
{
    (void)parent;
    /* os_modal owns the scrim, the card, the FONT and the teardown.
     *
     * This is the modal that shipped "PIN (6 d□gitos)": it had no scrim, so the
     * screen behind it stayed touchable, and no font, so on the top layer —
     * where nothing inherits the theme's — every accented character drew as a
     * box. Both were one forgotten line each. Neither can be forgotten now. */
    lv_obj_t *box = os_modal_open(OS_MODAL_CENTRE);

    lv_obj_t *q = lv_label_create(box);
    lv_label_set_text(q, T(T_LOCK_PIN));
    lv_obj_set_style_text_color(q, lv_color_hex(0xe6edf3), LV_PART_MAIN);

    s_unlock_ta = lv_textarea_create(box);
    lv_obj_set_width(s_unlock_ta, LV_PCT(100));
    lv_textarea_set_one_line(s_unlock_ta, true);
    lv_textarea_set_password_mode(s_unlock_ta, true);
    lv_textarea_set_max_length(s_unlock_ta, PIN_LEN);
    os_input_bind_number(s_unlock_ta);

    lv_obj_t *row = lv_obj_create(box);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(row, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);

    lv_obj_t *no = lv_button_create(row);
    lv_obj_add_event_cb(no, unlock_cancel_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *nl = lv_label_create(no);
    lv_label_set_text(nl, T(T_CLEAR));
    lv_obj_center(nl);

    lv_obj_t *ok = lv_button_create(row);
    lv_obj_add_event_cb(ok, unlock_ok_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *ol = lv_label_create(ok);
    lv_label_set_text(ol, T(T_SAVE));
    lv_obj_center(ol);
}

static void pin_save_cb(lv_event_t *e)
{
    (void)e;
    if (!s_pin_ta) return;
    const char *pin = lv_textarea_get_text(s_pin_ta);
    if (strlen(pin) != PIN_LEN) {          /* enforce a fixed 6-digit PIN */
        set_hint(T_PIN_BAD, 0xe5484d);
        return;
    }
    os_lock_set_pin(pin);
    lv_textarea_set_text(s_pin_ta, "");
    set_hint(T_PIN_OK, 0x2f9e44);
}
static void pin_clear_cb(lv_event_t *e)
{
    (void)e;
    if (os_lock_has_pin()) { ask_pin_to_clear(lv_event_get_target(e)); return; }
    os_lock_set_pin("");
    if (s_pin_ta) lv_textarea_set_text(s_pin_ta, "");
    set_hint(T_PIN_HELP, 0x7d8590);
}
static void lock_detail(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root);

    /* No switch: the lock screen is always there. What this screen sets is
     * whether getting past it needs a PIN. */
    lv_obj_t *pl = lv_label_create(c);
    lv_label_set_text(pl, T(T_LOCK_PIN));
    lv_obj_set_style_text_color(pl, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    lv_obj_set_style_pad_top(pl, 8, LV_PART_MAIN);

    s_pin_ta = lv_textarea_create(c);
    lv_obj_set_width(s_pin_ta, LV_PCT(100));
    lv_textarea_set_one_line(s_pin_ta, true);
    lv_textarea_set_password_mode(s_pin_ta, true);
    lv_textarea_set_accepted_chars(s_pin_ta, "0123456789");
    lv_textarea_set_max_length(s_pin_ta, PIN_LEN);
    os_input_bind_number(s_pin_ta);

    s_pin_hint = lv_label_create(c);
    lv_label_set_text(s_pin_hint, T(T_PIN_HELP));
    lv_obj_set_style_text_color(s_pin_hint, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(s_pin_hint, 6, LV_PART_MAIN);

    lv_obj_t *br = lv_obj_create(c);
    lv_obj_set_width(br, LV_PCT(100));
    lv_obj_set_height(br, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(br, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(br, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(br, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(br, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(br, LV_FLEX_FLOW_ROW);
    lv_obj_set_scrollable(br, false);
    lv_obj_t *save = lv_button_create(br);
    lv_obj_set_flex_grow(save, 1);
    lv_obj_add_event_cb(save, pin_save_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_center(lv_label_create(save));
    lv_label_set_text(lv_obj_get_child(save, 0), T(T_SAVE));
    lv_obj_t *clr = lv_button_create(br);
    lv_obj_set_flex_grow(clr, 1);
    lv_obj_add_event_cb(clr, pin_clear_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_center(lv_label_create(clr));
    lv_label_set_text(lv_obj_get_child(clr, 0), T(T_CLEAR));
}


/* network_detail() lived here: four rows, cable only, no toggle, no speed, and
 * a snapshot that never updated. It is settings_net.c now -- both transports,
 * both live. */

/* --- date & time detail --- */

static void clock24_cb(lv_event_t *e)
{
    os_time_set_24h(lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
}
static void tz_cb(lv_event_t *e)
{
    int i = (int)lv_dropdown_get_selected(lv_event_get_target(e));
    os_time_set_zone(os_time_zone_posix(i), os_time_zone_label(i));
}
static void datefmt_cb(lv_event_t *e)
{
    os_time_set_date_fmt((os_date_fmt_t)lv_dropdown_get_selected(lv_event_get_target(e)));
}
/* Automatic / Monday / Sunday -> the preference os_time stores (-1 / 0 / 6).
 *
 * A setting rather than a table keyed on the language, because the first day of
 * the week is a REGION rule: en-GB starts Monday and en-US Sunday, pt-PT Monday
 * and pt-BR Sunday. No language we ship can decide it alone. */
static void weekstart_cb(lv_event_t *e)
{
    static const int PREF[3] = {-1, 0, 6};
    uint32_t i = lv_dropdown_get_selected(lv_event_get_target(e));
    if (i < 3) os_time_set_week_start(PREF[i]);
}
static void datetime_detail(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root);

    lv_obj_t *cr = settings_row(c, settings_d(D_CLOCK24));
    lv_obj_t *sw = lv_switch_create(cr);
    if (os_time_is_24h()) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, clock24_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *tr = settings_row(c, settings_d(D_TIMEZONE));
    lv_obj_t *tz = settings_dropdown(tr, 150);
    char zopts[512];
    zopts[0] = '\0';
    for (int i = 0; i < os_time_zone_count(); i++) {
        strlcat(zopts, os_time_zone_label(i), sizeof(zopts));
        if (i + 1 < os_time_zone_count()) strlcat(zopts, "\n", sizeof(zopts));
    }
    settings_dropdown_options(tz, zopts);
    for (int i = 0; i < os_time_zone_count(); i++) {
        if (strcmp(os_time_zone_label(i), os_time_tz_label()) == 0) {
            lv_dropdown_set_selected(tz, i);
            break;
        }
    }
    lv_obj_add_event_cb(tz, tz_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *dr = settings_row(c, settings_d(D_DATEFMT));
    lv_obj_t *df = settings_dropdown(dr, 150);
    settings_dropdown_options(df, "31/12/2026\n12/31/2026\n2026-12-31\n31 Dec 2026");
    lv_dropdown_set_selected(df, (uint32_t)os_time_date_fmt());
    lv_obj_add_event_cb(df, datefmt_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *wr = settings_row(c, settings_d(D_WEEKSTART));
    lv_obj_t *ws = settings_dropdown(wr, 150);
    char wopts[160];
    /* The weekday names come from os_time, so they are already localized and
     * already agree with whatever the calendar draws in its header. They arrive
     * lower-case because that is how Spanish, French, Italian and Portuguese
     * write a weekday mid-sentence — but this is a menu entry, not a sentence,
     * so the first letter is raised. UTF-8 safe: every one of these starts with
     * an ASCII letter in all six languages. */
    char mon[24], sun[24];
    strlcpy(mon, os_time_weekday_name(0), sizeof(mon));
    strlcpy(sun, os_time_weekday_name(6), sizeof(sun));
    if (mon[0] >= 'a' && mon[0] <= 'z') mon[0] = (char)(mon[0] - 'a' + 'A');
    if (sun[0] >= 'a' && sun[0] <= 'z') sun[0] = (char)(sun[0] - 'a' + 'A');
    snprintf(wopts, sizeof(wopts), "%s\n%s\n%s", settings_d(D_WK_AUTO), mon, sun);
    settings_dropdown_options(ws, wopts);
    int pref = os_time_week_start_pref();
    lv_dropdown_set_selected(ws, pref == 0 ? 1 : (pref == 6 ? 2 : 0));
    lv_obj_add_event_cb(ws, weekstart_cb, LV_EVENT_VALUE_CHANGED, NULL);
}

/* --- battery detail --- */

static void fmt_minutes(int mins, char *out, size_t n)
{
    if (mins < 0) { strlcpy(out, "\xE2\x80\x94", n); return; }  /* em dash */
    if (mins < 60) snprintf(out, n, "%d min", mins);
    else snprintf(out, n, "%dh %02dm", mins / 60, mins % 60);
}

static int64_t battery_last_full(void)
{
    nvs_handle_t h;
    int64_t ts = 0;
    if (nvs_open("battery", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_i64(h, "lastfull", &ts);
        nvs_close(h);
    }
    return ts;
}

/* THE SCREEN IS ALIVE.
 *
 * A battery screen drawn once on entry would show a figure from thirty
 * seconds ago while the thing it describes is moving. Every value here is a label written once and rewritten on a timer,
 * which is the same arrangement the network screens use and for the same
 * reason -- rebuilding the card would throw away the scroll position.
 *
 * AND THE DRAW IS THE POINT. A percentage says how much is left; the current
 * says what is emptying it, and on this device that is the only place you can
 * see what a feature costs. Switching Remote ID on moves it by a couple of
 * hundred milliamps, in a second, on this screen. */
static lv_obj_t *s_bat_pc, *s_bat_bar, *s_bat_state;

/* The key label of the row a value label belongs to. settings_row() makes it
 * the row's first child, and this is the only screen that has to rewrite one:
 * the current row is called "Draw" or "Charge current" depending on which way
 * it is flowing, and a number that changes ROWS when a cable goes in is a
 * number somebody has to find again. */
static lv_obj_t *row_key_of(lv_obj_t *value)
{
    lv_obj_t *r = value ? lv_obj_get_parent(value) : NULL;
    return r ? lv_obj_get_child(r, 0) : NULL;
}
static lv_obj_t *s_bat_src, *s_bat_cur_k, *s_bat_cur, *s_bat_pw, *s_bat_v, *s_bat_t;
static lv_obj_t *s_bat_health, *s_bat_cycles, *s_bat_cap;
static lv_timer_t *s_bat_tick;

static void bat_set(lv_obj_t *l, const char *t)
{
    if (l && strcmp(lv_label_get_text(l), t) != 0) lv_label_set_text(l, t);
}

/* Amber below a fifth, green on a cable, and the ordinary blue otherwise.
 * The bar is the one thing on the screen read from across a table. */
static uint32_t bat_colour(const board_battery_t *b)
{
    if (b->external) return 0x2f9e44;
    return b->percent >= 0 && b->percent <= 20 ? 0xf0b429 : 0x4c8dff;
}

static void bat_refresh(void)
{
    board_battery_t b;
    if (!board_battery_read(&b) || !b.present) return;

    char v[48], t[24];

    snprintf(v, sizeof v, "%d", b.percent);
    bat_set(s_bat_pc, v);
    if (s_bat_bar) {
        lv_obj_set_width(s_bat_bar, LV_PCT(b.percent < 0 ? 0 :
                                           (b.percent > 100 ? 100 : b.percent)));
        lv_obj_set_style_bg_color(s_bat_bar, lv_color_hex(bat_colour(&b)), LV_PART_MAIN);
    }

    /* FOUR STATES, NOT TWO. A pack sitting full on a cable reports neither
     * discharging nor charging, and calling that "discharging" is how a device
     * on a charger tells you it is running down; a cable with nothing going in
     * short of full is the fourth -- the seconds before board.cpp decides the
     * battery is switched off -- and it must not read "Charging". */
    const char *status = b.full     ? settings_d(D_FULL)
                       : b.charging ? settings_d(D_CHARGING)
                       : b.external ? settings_d(D_BAT_ON_CABLE)
                                    : settings_d(D_DISCHARGING);
    fmt_minutes(b.minutes_left, t, sizeof t);
    if (b.minutes_left < 0) {
        snprintf(v, sizeof v, "%s", status);
    } else {
        char tail[32];
        snprintf(tail, sizeof tail,
                 b.charging ? settings_d(D_BAT_TILL_FULL) : settings_d(D_BAT_LEFT), t);
        snprintf(v, sizeof v, "%s \xC2\xB7 %s", status, tail);
    }
    bat_set(s_bat_state, v);

    bat_set(s_bat_src, settings_d(b.external ? D_SRC_EXTERNAL : D_SRC_BATTERY));

    /* The label changes with the direction, not the row: a number that swaps
     * places when a cable goes in is a number you have to find again. */
    bat_set(s_bat_cur_k, settings_d(b.charging ? D_BAT_IN : D_BAT_DRAW));
    if (b.current_ma < 0) snprintf(v, sizeof v, "\xE2\x80\x94");
    else snprintf(v, sizeof v, "%s%d mA", b.charging ? "+ " : "", b.current_ma);
    bat_set(s_bat_cur, v);

    if (b.power_mw < 0) snprintf(v, sizeof v, "\xE2\x80\x94");
    else if (b.power_mw >= 1000) snprintf(v, sizeof v, "%d.%02d W",
                                          b.power_mw / 1000, (b.power_mw % 1000) / 10);
    else snprintf(v, sizeof v, "%d mW", b.power_mw);
    bat_set(s_bat_pw, v);

    if (b.voltage_mv < 0) snprintf(v, sizeof v, "\xE2\x80\x94");
    else snprintf(v, sizeof v, "%d.%02d V", b.voltage_mv / 1000, (b.voltage_mv % 1000) / 10);
    bat_set(s_bat_v, v);

    if (!b.has_temp) snprintf(v, sizeof v, "\xE2\x80\x94");
    else snprintf(v, sizeof v, "%d.%d \xC2\xB0""C", b.temp_c10 / 10, abs(b.temp_c10 % 10));
    bat_set(s_bat_t, v);

    if (b.health >= 0) { snprintf(v, sizeof v, "%d%%", b.health); bat_set(s_bat_health, v); }
    if (b.cycles >= 0) { snprintf(v, sizeof v, "%d", b.cycles);   bat_set(s_bat_cycles, v); }
    /* Full charge capacity is what it holds TODAY, which is the number that
     * makes "health" mean something instead of being a bare percentage. */
    if (b.capacity_mah >= 0 && b.full_mah > 0) {
        snprintf(v, sizeof v, "%d / %d mAh", b.capacity_mah, b.full_mah);
        bat_set(s_bat_cap, v);
    }
}

static void bat_tick(lv_timer_t *t) { (void)t; bat_refresh(); }

static void bat_gone(lv_event_t *e)
{
    (void)e;
    if (s_bat_tick) { lv_timer_delete(s_bat_tick); s_bat_tick = NULL; }
    s_bat_pc = s_bat_bar = s_bat_state = s_bat_src = NULL;
    s_bat_cur_k = s_bat_cur = s_bat_pw = s_bat_v = s_bat_t = NULL;
    s_bat_health = s_bat_cycles = s_bat_cap = NULL;
}

static void battery_detail(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root);

    board_battery_t b;
    if (!board_battery_read(&b)) {
        settings_info_row(c, settings_d(D_BAT_STATUS), settings_d(D_BAT_NA));
        return;
    }
    /* The gauge answered and sees no pack: the device is on the cable alone,
     * which is worth saying in those words rather than "not available". */
    if (!b.present) {
        settings_info_row(c, settings_d(D_BAT_SOURCE), settings_d(D_SRC_EXT_ONLY));
        settings_info_row(c, settings_d(D_BAT_STATUS), settings_d(D_BAT_NONE));
        return;
    }

    /* --- the summary, which is what somebody came to see ---------------- */
    lv_obj_t *hero = lv_obj_create(c);
    lv_obj_remove_style_all(hero);
    lv_obj_set_width(hero, LV_PCT(100));
    lv_obj_set_height(hero, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(hero, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_ver(hero, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_row(hero, 8, LV_PART_MAIN);

    /* THE NUMBER AND THE SIGN ARE TWO LABELS, because aether_display_48 is a
     * deliberate subset -- digits, sign, separators, degree -- and has no '%'.
     * One label would render the number large and the per-cent through the
     * 16 px fallback, which is exactly the mismatch --audit-fonts exists to
     * catch. Two labels put the unit in a face that has it. */
    lv_obj_t *big = lv_obj_create(hero);
    lv_obj_remove_style_all(big);
    lv_obj_set_width(big, LV_PCT(100));
    lv_obj_set_height(big, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(big, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(big, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END,
                          LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_column(big, 3, LV_PART_MAIN);

    s_bat_pc = lv_label_create(big);
    lv_obj_set_style_text_font(s_bat_pc, &aether_display_48, LV_PART_MAIN);
    lv_label_set_text(s_bat_pc, "");
    lv_obj_t *pct = lv_label_create(big);
    lv_obj_set_style_text_font(pct, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_color(pct, lv_color_hex(0x8b949e), LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(pct, 6, LV_PART_MAIN);
    lv_label_set_text(pct, "%");

    /* A track with a fill inside it rather than lv_bar: the fill is a plain
     * object whose width is a percentage, which is one property to rewrite on
     * the tick and no style parts to fight. */
    lv_obj_t *track = lv_obj_create(hero);
    lv_obj_remove_style_all(track);
    lv_obj_set_width(track, LV_PCT(100));
    lv_obj_set_height(track, 10);
    lv_obj_set_style_radius(track, 5, LV_PART_MAIN);
    lv_obj_set_style_bg_color(track, lv_color_hex(0x21262d), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(track, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_scrollable(track, false);

    s_bat_bar = lv_obj_create(track);
    lv_obj_remove_style_all(s_bat_bar);
    lv_obj_set_height(s_bat_bar, LV_PCT(100));
    lv_obj_set_style_radius(s_bat_bar, 5, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_bat_bar, LV_OPA_COVER, LV_PART_MAIN);

    s_bat_state = lv_label_create(hero);
    lv_label_set_long_mode(s_bat_state, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_bat_state, LV_PCT(100));
    lv_obj_set_style_text_color(s_bat_state, lv_color_hex(0x8b949e), LV_PART_MAIN);
    lv_label_set_text(s_bat_state, "");

    /* --- what it is doing this second ------------------------------------ */
    /* The groups hang off `root`, not off the card settings_detail_root() just
     * made: a heading inside a card is a heading in the middle of a list, and
     * the two cards below would have been cards inside a card. */
    settings_group_head(root, settings_d(D_BAT_NOW));
    lv_obj_t *now = settings_card(root);
    s_bat_src = settings_value_row(now, settings_d(D_BAT_SOURCE), "");
    s_bat_cur = settings_value_row(now, settings_d(D_BAT_DRAW), "");
    s_bat_cur_k = row_key_of(s_bat_cur);
    s_bat_pw  = settings_value_row(now, settings_d(D_BAT_POWER), "");
    s_bat_v   = settings_value_row(now, settings_d(D_BAT_VOLT), "");
    s_bat_t   = settings_value_row(now, settings_d(D_BAT_TEMP), "");

    /* --- and what the pack is, which barely moves ------------------------ */
    settings_group_head(root, settings_d(D_BAT_PACK));
    lv_obj_t *pack = settings_card(root);
    s_bat_health = settings_value_row(pack, settings_d(D_HEALTH), "\xE2\x80\x94");
    s_bat_cycles = settings_value_row(pack, settings_d(D_CYCLES), "\xE2\x80\x94");
    s_bat_cap    = settings_value_row(pack, settings_d(D_BAT_CAP), "\xE2\x80\x94");

    char v[40];
    int64_t ts = battery_last_full();
    if (ts > 1700000000) os_time_stamp((long long)ts, v, sizeof(v));
    else                 strlcpy(v, settings_d(D_UNKNOWN), sizeof v);
    settings_info_row(pack, settings_d(D_LASTFULL), v);

    bat_refresh();
    s_bat_tick = lv_timer_create(bat_tick, 1000, NULL);
    lv_obj_add_event_cb(root, bat_gone, LV_EVENT_DELETE, NULL);
}

/* --- the keyboard accessory ----------------------------------------------
 *
 * ONE SCREEN THAT WORKS WITH THE THING UNPLUGGED, because that is the state it
 * is in most of the time and "there is nothing here" is a worse answer than
 * saying so. The row at the top is the live truth -- the interrupt line the
 * accessory pulls up is a GPIO read, so this notices one being plugged in
 * without a reboot, which is the whole reason it is polled rather than read
 * once from board_info(). */
static lv_obj_t *s_kbd_state, *s_kbd_card, *s_kbd_keys, *s_kbd_none;
/* The legend under the LED choice: which colour means what, in this mode. */
static lv_obj_t *s_kbd_legend, *s_kbd_legend_l[3];
static lv_timer_t *s_kbd_tick;

static void kbd_backlight_cb(lv_event_t *e)
{
    os_power_set_kbd_backlight((int)lv_slider_get_value(lv_event_get_target(e)));
}

static void kbd_mode_cb(lv_event_t *e)
{
    os_input_set_kb_mode((os_kb_mode_t)lv_dropdown_get_selected(lv_event_get_target(e)));
}

static void kbd_rot_cb(lv_event_t *e)
{
    const bool on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
    os_ui_set_keyboard_landscape(on);
    /* Immediately, rather than at the next OS tick: a switch whose effect
     * arrives a second later is a switch somebody presses twice. */
    os_ui_keyboard_landscape_apply(board_keyboard_present());
}

/* THE COLOUR IS THE KEY. Three LEDs with no labels on the accessory, so the
 * one place that can say what green means is here, beside the choice that
 * decides it. Written for the mode, and gone with OFF -- a legend for three
 * dark LEDs explains nothing. */
static void kbd_legend_fill(os_kbdled_mode_t mode)
{
    if (!s_kbd_legend) return;
    const char *radio[3] = { "NFC", "Sub-GHz", settings_d(D_KBD_L_24) };
    const char *keys[3]  = { settings_d(D_KBD_L_CAPS), "Fn", "Alt" };
    const char *const *txt = mode == OS_KBDLED_KEYS ? keys : radio;
    for (int i = 0; i < 3; i++) lv_label_set_text(s_kbd_legend_l[i], txt[i]);
    if (mode == OS_KBDLED_OFF) lv_obj_set_hidden(s_kbd_legend, true);
    else                       lv_obj_set_hidden(s_kbd_legend, false);
}

static void kbd_led_cb(lv_event_t *e)
{
    const os_kbdled_mode_t m =
        (os_kbdled_mode_t)lv_dropdown_get_selected(lv_event_get_target(e));
    os_kbdled_set_mode(m);
    kbd_legend_fill(m);
}

static void kbd_refresh(void)
{
    /* Probing is what turns an accessory that has just appeared into one the
     * rest of the system can use; it costs a GPIO read once it is up. */
    /* WAS IT THERE LAST TIME. An accessory that has just appeared needs its
     * remembered level pushed at it once -- the board comes up with the output
     * parked low, and nothing else would ever set it. */
    static bool was;
    const bool here = board_keyboard_probe();
    if (here && !was) os_power_kbd_apply();
    was = here;
    if (s_kbd_state)
        lv_label_set_text(s_kbd_state, settings_d(here ? D_KBD_PRESENT : D_KBD_ABSENT));
    lv_obj_t *const with[] = { s_kbd_card, s_kbd_keys };
    for (int i = 0; i < 2; i++) {
        if (!with[i]) continue;
        if (here) lv_obj_set_hidden(with[i], false);
        else      lv_obj_set_hidden(with[i], true);
    }
    if (s_kbd_none) {
        if (here) lv_obj_set_hidden(s_kbd_none, true);
        else      lv_obj_set_hidden(s_kbd_none, false);
    }
}

static void kbd_tick(lv_timer_t *t) { (void)t; kbd_refresh(); }

static void kbd_gone(lv_event_t *e)
{
    (void)e;
    if (s_kbd_tick) { lv_timer_delete(s_kbd_tick); s_kbd_tick = NULL; }
    s_kbd_state = s_kbd_card = s_kbd_keys = s_kbd_none = NULL;
    s_kbd_legend = NULL;
}

static void keyboard_detail(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root);
    s_kbd_state = settings_value_row(c, settings_d(D_KBD_PRESENT), "");
    /* The row's own label is the state; the key beside it names the accessory,
     * so it reads "Keyboard — Attached" rather than "Attached — Attached". */
    lv_label_set_text(lv_obj_get_child(lv_obj_get_parent(s_kbd_state), 0), T(T_KEYBOARD));

    s_kbd_card = settings_card(root);
    const int bl = os_power_kbd_backlight();
    lv_obj_t *br = settings_row(s_kbd_card, settings_d(D_KBD_BACKLIGHT));
    lv_obj_t *slider = lv_slider_create(br);
    lv_obj_set_width(slider, 150);
    /* Include the default knob overhang and its pressed-state growth. */
    lv_obj_set_style_margin_hor(slider, 16, LV_PART_MAIN);
    lv_slider_set_range(slider, 0, 100);
    lv_slider_set_value(slider, bl, LV_ANIM_OFF);
    lv_obj_add_event_cb(slider, kbd_backlight_cb, LV_EVENT_VALUE_CHANGED, NULL);

    /* The mode is not gated on an accessory being attached, and deliberately:
     * "physical only" is a thing you may want to set BEFORE plugging one in,
     * and a control that appears and disappears is one nobody finds twice. */
    lv_obj_t *mr = settings_row(s_kbd_card, settings_d(D_KBD_MODE));
    lv_obj_t *md = settings_dropdown(mr, 170);
    {
        char opts[128];
        const char *items[3] = { settings_d(D_KBD_M_SCREEN),
                                 settings_d(D_KBD_M_PHYS),
                                 settings_d(D_KBD_M_BOTH) };
        join_labels(opts, sizeof opts, items, 3);
        settings_dropdown_options(md, opts);
    }
    lv_dropdown_set_selected(md, (uint32_t)os_input_kb_mode());
    lv_obj_add_event_cb(md, kbd_mode_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *rr = settings_row(s_kbd_card, settings_d(D_KBD_ROT));
    lv_obj_t *rsw = lv_switch_create(rr);
    if (os_ui_keyboard_landscape()) lv_obj_add_state(rsw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(rsw, kbd_rot_cb, LV_EVENT_VALUE_CHANGED, NULL);

    /* The OS drives the LEDs now (os_kbdled); what a person chooses is what
     * they mean. Three switches of their own would be overwritten by the next
     * radio that woke up. */
    lv_obj_t *lr = settings_row(s_kbd_card, settings_d(D_KBD_LEDS));
    lv_obj_t *ld = settings_dropdown(lr, 170);
    {
        char opts[128];
        const char *items[3] = { settings_d(D_KBD_L_RADIO),
                                 settings_d(D_KBD_L_KEYS),
                                 settings_d(D_KBD_L_OFF) };
        join_labels(opts, sizeof opts, items, 3);
        settings_dropdown_options(ld, opts);
    }
    lv_dropdown_set_selected(ld, (uint32_t)os_kbdled_mode());
    lv_obj_add_event_cb(ld, kbd_led_cb, LV_EVENT_VALUE_CHANGED, NULL);

    /* The legend, right-aligned under the choice it explains: a dot in each
     * LED's colour, left to right as they sit on the accessory. */
    static const uint32_t LED_RGB[3] = { 0x3fb950, 0xf85149, 0xf0883e };
    s_kbd_legend = lv_obj_create(s_kbd_card);
    lv_obj_remove_style_all(s_kbd_legend);
    lv_obj_set_size(s_kbd_legend, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_kbd_legend, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_kbd_legend, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(s_kbd_legend, 28, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(s_kbd_legend, 14, LV_PART_MAIN);
    lv_obj_set_scrollable(s_kbd_legend, false);
    for (int i = 0; i < 3; i++) {
        lv_obj_t *item = lv_obj_create(s_kbd_legend);
        lv_obj_remove_style_all(item);
        lv_obj_set_size(item, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(item, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(item, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(item, 10, LV_PART_MAIN);
        lv_obj_set_scrollable(item, false);
        lv_obj_set_clickable(item, false);
        lv_obj_t *dot = lv_obj_create(item);
        lv_obj_remove_style_all(dot);
        lv_obj_set_size(dot, 16, 16);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_bg_color(dot, lv_color_hex(LED_RGB[i]), LV_PART_MAIN);
        s_kbd_legend_l[i] = lv_label_create(item);
        lv_obj_set_style_text_font(s_kbd_legend_l[i], &aether_font_20, LV_PART_MAIN);
        lv_obj_set_style_text_color(s_kbd_legend_l[i], lv_color_hex(0x7d8590), LV_PART_MAIN);
    }
    kbd_legend_fill(os_kbdled_mode());

    /* ONE LINE OF TEXT, whichever state it is in: what to do when it is
     * unplugged, the keys that are not obvious when it is plugged in. The
     * controls explain themselves; a paragraph per control was a manual. */
    s_kbd_keys = lv_label_create(root);
    lv_label_set_text(s_kbd_keys, settings_d(D_KBD_KEYS_NOTE));
    lv_label_set_long_mode(s_kbd_keys, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_kbd_keys, LV_PCT(100));
    lv_obj_set_style_text_font(s_kbd_keys, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_kbd_keys, lv_color_hex(0x7d8590), LV_PART_MAIN);

    s_kbd_none = lv_label_create(root);
    lv_label_set_text(s_kbd_none, settings_d(D_KBD_NONE_NOTE));
    lv_label_set_long_mode(s_kbd_none, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_kbd_none, LV_PCT(100));
    lv_obj_set_style_text_color(s_kbd_none, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_set_style_pad_left(s_kbd_none, 4, LV_PART_MAIN);

    kbd_refresh();
    s_kbd_tick = lv_timer_create(kbd_tick, 1000, NULL);
    lv_obj_add_event_cb(root, kbd_gone, LV_EVENT_DELETE, NULL);
}

/* Only on a device that has ever had one plugged in -- a row for an accessory
 * nobody owns is a row that has to be explained. It appears the moment one is
 * attached, because board_info() is refreshed by the probe. */
static const char *st_kbd(void)
{
    /* THE CACHED FLAG, NOT THE ATTACH GPIO. That pin doubles as the TCA8418's
     * active-low interrupt, so once the matrix is running an unread key holds
     * it down and a raw read says "absent" -- which is what this row showed,
     * permanently, while the detail screen one tap away said "present" because
     * it asks probe(). See board_keyboard_present() in board.h. */
    return settings_d(board_keyboard_present() ? D_KBD_PRESENT : D_KBD_ABSENT);
}

/* --- factory reset detail --- */

static void reset_do_cb(lv_event_t *e)
{
    (void)e;
    nvs_flash_erase();
    board_sd_unmount();
    board_restart();
}

static lv_obj_t *reset_label(lv_obj_t *parent, const char *text,
                             const lv_font_t *font, uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_width(label, LV_PCT(100));
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(label, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, lv_color_hex(color), LV_PART_MAIN);
    return label;
}

static lv_obj_t *reset_button(lv_obj_t *parent, const char *text, int height,
                              uint32_t color, lv_event_cb_t cb)
{
    lv_obj_t *btn = lv_button_create(parent);
    lv_obj_set_size(btn, LV_PCT(100), height);
    lv_obj_set_style_bg_color(btn, lv_color_hex(color), LV_PART_MAIN);
    lv_obj_set_style_radius(btn, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *label = reset_label(btn, text, &aether_font_26, 0xffffff);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_center(label);
    return btn;
}

static void reset_cancel_cb(lv_event_t *e)
{
    (void)e;
    os_modal_close();
}

static void reset_actions_layout(lv_obj_t *row)
{
    bool wide = lv_display_get_horizontal_resolution(NULL) >
                lv_display_get_vertical_resolution(NULL);
    lv_obj_set_flex_flow(row, wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    for (uint32_t i = 0; i < lv_obj_get_child_count(row); ++i) {
        lv_obj_t *btn = lv_obj_get_child(row, i);
        lv_obj_set_width(btn, wide ? 0 : LV_PCT(100));
        lv_obj_set_flex_grow(btn, wide ? 1 : 0);
    }
}

static void reset_actions_resize(lv_event_t *e)
{
    reset_actions_layout(lv_event_get_current_target(e));
}

static void reset_ask_cb(lv_event_t *e)
{
    (void)e;
    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
    reset_label(card, settings_d(D_RESET_CONFIRM), &aether_font_32, 0xe6edf3);
    reset_label(card, settings_d(D_RESET_CONFIRM_WARN), &aether_font_26, 0xe6edf3);

    lv_obj_t *row = lv_obj_create(card);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_gap(row, OS_TOUCH_GAP, LV_PART_MAIN);
    reset_button(row, settings_d(D_RESET_CANCEL), OS_ROW_MIN, 0x282f39, reset_cancel_cb);
    reset_button(row, settings_d(D_RESET_DO), OS_ROW_MIN, 0xda3633, reset_do_cb);
    reset_actions_layout(row);
    lv_obj_add_event_cb(row, reset_actions_resize, LV_EVENT_SIZE_CHANGED, NULL);
}

static void reset_detail(lv_obj_t *root)
{
    lv_obj_t *card = settings_detail_root(root);
    lv_obj_set_style_pad_all(root, 32, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 16, LV_PART_MAIN);
    lv_obj_t *title = reset_label(root, T(T_RESET), &aether_font_32, 0xe6edf3);
    lv_obj_move_to_index(title, 0);
    lv_obj_t *group = reset_label(root, settings_d(D_RESET_GROUP), &aether_font_20, 0x9aa4b2);
    lv_obj_move_to_index(group, 1);
    lv_obj_set_style_pad_all(card, 24, LV_PART_MAIN);
    reset_label(card, settings_d(D_RESET_WARN), &aether_font_26, 0xe6edf3);
    reset_label(root, settings_d(D_RESET_KEEP), &aether_font_20, 0x9aa4b2);
    lv_obj_t *btn = reset_button(root, settings_d(D_RESET_BTN), OS_TOUCH_COMFY,
                                 0xda3633, reset_ask_cb);
    lv_obj_set_style_margin_top(btn, 16, LV_PART_MAIN);
}

/* Defined with the maps section below, used by the storage breakdown above
 * it: the tile tree is the one directory whose size cannot be measured on a
 * UI task, so both screens describe it the same way. */
static void tile_zooms(const char *dir, char *out, size_t cap);

/* --- storage detail --- */

static void gb(uint64_t bytes, char *out, size_t n)
{
    double g = (double)bytes / (1024.0 * 1024.0 * 1024.0);
    if (g >= 1.0) snprintf(out, n, "%.1f GB", g);
    else snprintf(out, n, "%.0f MB", (double)bytes / (1024.0 * 1024.0));
}

/* --- the internal partition, and taking a broom to it ---------------------
 *
 * Here rather than in the Calendar because this is where the number that
 * explains WHY you would prune already lives, and because one place to do it
 * beats two that can drift. The full-storage message in Contacts links here.
 */

/* Days for each cutoff, matching the dropdown below. A month is 30 days: this
 * decides what to delete, not what to put in a contract. */
static const int PRUNE_DAYS[] = {30, 90, 180, 365};
static const int PRUNE_IDS[]  = {D_P_1M, D_P_3M, D_P_6M, D_P_1Y};

static lv_obj_t *s_prune_dd;
static lv_obj_t *s_prune_btn;
static lv_obj_t *s_prune_msg;
static int       s_prune_n = -1;      /* -1 = not counted yet */

static void prune_label(void)
{
    if (!s_prune_btn) return;
    lv_obj_t *l = lv_obj_get_child(s_prune_btn, 0);
    char b[64];
    if (s_prune_n < 0)       snprintf(b, sizeof b, "%s", settings_d(D_PRUNE_CHECK));
    else if (s_prune_n == 0) snprintf(b, sizeof b, "%s", settings_d(D_PRUNE_NONE));
    else                     snprintf(b, sizeof b, settings_d(D_PRUNE_N), s_prune_n);
    lv_label_set_text(l, b);
    lv_obj_set_style_bg_color(s_prune_btn,
                              lv_color_hex(s_prune_n > 0 ? 0xda3633 : 0x30363d),
                              LV_PART_MAIN);
}

static void prune_cutoff_cb(lv_event_t *e)
{
    (void)e;
    /* The count belongs to a cutoff. Changing the cutoff without clearing it
     * would leave a red "Delete 37 events" button that means a different 37. */
    s_prune_n = -1;
    if (s_prune_msg) lv_label_set_text(s_prune_msg, "");
    prune_label();
}

static void prune_cb(lv_event_t *e)
{
    (void)e;
    os_haptic_click();
    int days = PRUNE_DAYS[lv_dropdown_get_selected(s_prune_dd)];

    if (s_prune_n < 0) {
        /* Count first, always. The second tap is the one that deletes, and it
         * says the number out loud before it does. */
        s_prune_n = svc_calendar_prune_count(days);
        prune_label();
        return;
    }
    if (s_prune_n == 0) return;

    int gone = svc_calendar_prune(days);
    if (s_prune_msg) {
        char b[64];
        snprintf(b, sizeof b, settings_d(D_PRUNE_DONE), gone);
        lv_label_set_text(s_prune_msg, b);
    }
    s_prune_n = -1;
    prune_label();
}

static void internal_storage(lv_obj_t *root)
{
    settings_group_head(root, settings_d(D_INTERNAL));
    lv_obj_t *c = settings_card(root);

    size_t total = 0, used = 0;
    os_store_usage(&total, &used);
    char v[32];
    gb(total, v, sizeof v);          settings_info_row(c, settings_d(D_SD_TOTAL), v);
    gb(used, v, sizeof v);           settings_info_row(c, settings_d(D_SD_USED), v);
    gb(total - used, v, sizeof v);   settings_info_row(c, settings_d(D_SD_FREE), v);

    lv_obj_t *bar = lv_bar_create(c);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, 8);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x21262d), LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar, lv_color_hex(os_store_low() ? 0xda3633 : 0x2f9e44),
                              LV_PART_INDICATOR);
    lv_bar_set_range(bar, 0, 100);
    lv_bar_set_value(bar, total ? (int32_t)((used * 100) / total) : 0, LV_ANIM_OFF);

    char items[64];
    snprintf(items, sizeof items, settings_d(D_INT_ITEMS),
             app_contacts_count(), svc_calendar_count());
    lv_obj_t *it = lv_label_create(c);
    lv_label_set_text(it, items);
    lv_obj_set_style_text_color(it, lv_color_hex(0x7d8590), LV_PART_MAIN);

    if (os_store_low()) {
        lv_obj_t *w = lv_label_create(root);
        lv_label_set_text(w, settings_d(D_LOW));
        lv_obj_set_style_text_color(w, lv_color_hex(0xe5484d), LV_PART_MAIN);
        lv_obj_set_style_pad_ver(w, 6, LV_PART_MAIN);
    }

    lv_obj_t *n = lv_label_create(root);
    lv_label_set_text(n, settings_d(D_INT_NOTE));
    lv_label_set_long_mode(n, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(n, LV_PCT(100));
    lv_obj_set_style_text_color(n, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_set_style_pad_ver(n, 8, LV_PART_MAIN);

    /* --- the broom --- */
    settings_group_head(root, settings_d(D_PRUNE));
    lv_obj_t *pc = settings_card(root);

    lv_obj_t *rowo = lv_obj_create(pc);
    lv_obj_set_width(rowo, LV_PCT(100));
    lv_obj_set_height(rowo, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(rowo, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(rowo, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(rowo, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(rowo, false);
    lv_obj_t *ol = lv_label_create(rowo);
    lv_label_set_text(ol, settings_d(D_PRUNE_OLDER));
    lv_obj_align(ol, LV_ALIGN_LEFT_MID, 0, 0);

    char opts[128] = "";
    for (unsigned i = 0; i < sizeof PRUNE_DAYS / sizeof PRUNE_DAYS[0]; i++) {
        if (i) strncat(opts, "\n", sizeof opts - strlen(opts) - 1);
        strncat(opts, settings_d(PRUNE_IDS[i]), sizeof opts - strlen(opts) - 1);
    }
    s_prune_dd = settings_dropdown(rowo, 150);
    settings_dropdown_options(s_prune_dd, opts);
    lv_dropdown_set_selected(s_prune_dd, 0);      /* one month, as asked for */
    lv_obj_align(s_prune_dd, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_add_event_cb(s_prune_dd, prune_cutoff_cb, LV_EVENT_VALUE_CHANGED, NULL);

    s_prune_n = -1;
    s_prune_btn = lv_button_create(pc);
    lv_obj_set_width(s_prune_btn, LV_PCT(100));
    lv_obj_set_style_radius(s_prune_btn, 10, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(s_prune_btn, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(s_prune_btn, prune_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *pl = lv_label_create(s_prune_btn);
    lv_label_set_text(pl, "");
    lv_obj_center(pl);
    prune_label();

    s_prune_msg = lv_label_create(pc);
    lv_label_set_text(s_prune_msg, "");
    lv_obj_set_style_text_color(s_prune_msg, lv_color_hex(0x2f9e44), LV_PART_MAIN);

    lv_obj_t *k = lv_label_create(root);
    lv_label_set_text(k, settings_d(D_PRUNE_KEEPS));
    lv_label_set_long_mode(k, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(k, LV_PCT(100));
    lv_obj_set_style_text_color(k, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_set_style_pad_ver(k, 8, LV_PART_MAIN);
}

static void storage_detail(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root);
    uint64_t total = 0, freeb = 0;
    if (!board_sd_usage(&total, &freeb)) {
        settings_info_row(c, "microSD", settings_d(D_SD_NONE));
        internal_storage(root);      /* the internal half does not need a card */
        return;
    }
    char v[32];
    gb(total, v, sizeof(v));            settings_info_row(c, settings_d(D_SD_TOTAL), v);
    gb(total - freeb, v, sizeof(v));    settings_info_row(c, settings_d(D_SD_USED), v);
    gb(freeb, v, sizeof(v));            settings_info_row(c, settings_d(D_SD_FREE), v);

    lv_obj_t *bar = lv_bar_create(c);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, 8);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x21262d), LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x2f9e44), LV_PART_INDICATOR);
    lv_bar_set_range(bar, 0, 100);
    lv_bar_set_value(bar, total ? (int32_t)(((total - freeb) * 100) / total) : 0, LV_ANIM_OFF);

    /* WHERE it went, not just how much. "3,1 GB used" is a number nobody can
     * act on; "Mapas 2,8 GB" is the one line that tells somebody what to
     * delete. Walked when the screen opens and never on a tick — a tile cache
     * is thousands of files and this is not free. */
    settings_group_head(root, settings_d(D_SD_BREAKDOWN));
    lv_obj_t *bc = settings_card(root);
    static const struct { int id; const char *dir; } WHERE[] = {
        {D_SD_TILES,  OS_SD_MAPS},
        {D_SD_PHOTOS, OS_SD_DCIM},
        {D_SD_MUSIC,  OS_SD_MUSIC},
        {D_SD_RECS,   OS_SD_RECORDINGS},
        {D_SD_MESH,   OS_SD_MESH},
        {D_SD_NOTES,  OS_SD_NOTES},
    };
    /* A BUDGET PER DIRECTORY, because one of them can be a million files.
     *
     * This walked each tree to the end, stat()ing every file, on the LVGL
     * task -- fine for the "thousands of files" the note above assumed, and a
     * screen that never opens once a card is full of map tiles. Each row now
     * gets 250 ms and says "≥" when that was not enough: a floor is honest,
     * and a number presented as exact when it is a tenth of the truth is not. */
    for (size_t i = 0; i < sizeof WHERE / sizeof *WHERE; i++) {
        /* TILES ARE COUNTED IN ZOOM LEVELS, NOT MEGABYTES. It is the one
         * directory that can hold a million files, so it is the one whose size
         * cannot be had cheaply -- and the levels are the thing worth knowing
         * before leaving signal anyway. The other five are small enough to
         * measure and their sizes are what this screen is for. */
        if (WHERE[i].id == D_SD_TILES) {
            char z[64], zd[256];
            snprintf(zd, sizeof zd, "%s/%s", OS_SD_MAPS, svc_tiles_source());
            tile_zooms(zd, z, sizeof z);
            if (z[0]) settings_info_row(bc, settings_d(WHERE[i].id), z);
            continue;
        }
        bool complete = true;
        const size_t b = os_storage_dir_bytes_within(WHERE[i].dir, 250, NULL,
                                                     &complete);
        /* A directory that holds nothing is not listed. Six rows of "0 B" on a
         * fresh card says nothing and hides the one row that matters. */
        if (b == 0) continue;
        char sz[40], row[48];
        os_storage_format_bytes(b, sz, sizeof sz);
        snprintf(row, sizeof row, "%s%s", complete ? "" : "≥ ", sz);
        settings_info_row(bc, settings_d(WHERE[i].id), row);
    }

    /* Whether this device can name a vendor at all. The tables are not part of
     * the firmware, so "no vendor shown" has two causes — unlisted block, or no
     * table — and only one of them is worth doing something about. */
    settings_group_head(root, settings_d(D_VENDOR_DB));
    lv_obj_t *vc = settings_card(root);
    settings_info_row(vc, settings_d(D_VENDOR_DB),
                      vendor_db_available() ? settings_d(D_VENDOR_YES)
                                            : settings_d(D_VENDOR_NO));
    lv_obj_t *vn = lv_label_create(root);
    lv_label_set_text(vn, settings_d(D_VENDOR_NOTE));
    lv_label_set_long_mode(vn, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(vn, LV_PCT(100));
    lv_obj_set_style_text_color(vn, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_set_style_pad_ver(vn, 10, LV_PART_MAIN);

    internal_storage(root);
}

/* --- Sound & haptics ---
 * Everything the control centre offers lives here too, so Settings is a
 * complete surface rather than a subset. */

static void volume_cb(lv_event_t *e)
{
    os_audio_set_volume((int)lv_slider_get_value(lv_event_get_target(e)));
}
static void ringer_cb(lv_event_t *e)
{
    const uint32_t i = lv_dropdown_get_selected(lv_event_get_target(e));
    if (i < OS_RINGER_COUNT) os_audio_set_ringer(OS_RINGER_ORDER[i]);
}
static void haptic_en_cb(lv_event_t *e)
{
    os_haptic_set_enabled(lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
}
static void haptic_keys_cb(lv_event_t *e)
{
    os_haptic_set_keys_enabled(lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
}
static void haptic_str_cb(lv_event_t *e)
{
    os_haptic_set_strength((int)lv_slider_get_value(lv_event_get_target(e)));
    os_haptic_click();          /* feel the change you just made */
}

static void sound_detail(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root);

    lv_obj_t *vr = settings_row(c, settings_d(D_VOLUME));
    lv_obj_t *vol = lv_slider_create(vr);
    lv_obj_set_width(vol, 150);
    /* Include the default knob overhang and its pressed-state growth. */
    lv_obj_set_style_margin_hor(vol, 16, LV_PART_MAIN);
    lv_slider_set_range(vol, 0, 100);
    lv_slider_set_value(vol, os_audio_volume(), LV_ANIM_OFF);
    lv_obj_add_event_cb(vol, volume_cb, LV_EVENT_VALUE_CHANGED, NULL);
    settings_mirror_add(vol, MIRROR_SLIDER, rd_volume);

    lv_obj_t *rr = settings_row(c, settings_d(D_RINGER));
    /* Wider than the other dropdowns: "Sonido y vibración" is the longest
     * value on this screen and it is the default one, so a box sized for
     * "Sonido" would show the default clipped. */
    lv_obj_t *rd = settings_dropdown(rr, 220);
    /* WHAT EACH MODE ACTUALLY DOES, in the order they are worth reading. The
     * fourth was the one somebody asked for -- a notification that makes a
     * sound and does not buzz -- and it is only expressible because the sound
     * and the buzz now ask the ringer separately. */
    char opts[192];
    snprintf(opts, sizeof(opts), "%s\n%s\n%s\n%s",
             settings_d(D_R_SOUND), settings_d(D_R_SOUND_ONLY),
             settings_d(D_R_VIB), settings_d(D_R_SIL));
    settings_dropdown_options(rd, opts);
    lv_dropdown_set_selected(rd, (uint32_t)os_ringer_rank(os_audio_ringer()));
    lv_obj_add_event_cb(rd, ringer_cb, LV_EVENT_VALUE_CHANGED, NULL);
    settings_mirror_add(rd, MIRROR_DROPDOWN, rd_ringer);

    /* No early return here: the haptic rows are what is absent, not the rest of
     * the screen. A `return` would quietly skip everything added below it —
     * settings_mirror_start() among them, so the volume and ringer would stop
     * following the control centre on any device without an actuator. */
    if (!os_haptic_available()) {
        settings_info_row(c, settings_d(D_HAPTIC), settings_d(D_NO_HAPTIC));
        settings_mirror_start(c);
        return;
    }

    lv_obj_t *hr = settings_row(c, settings_d(D_HAPTIC));
    lv_obj_t *hsw = lv_switch_create(hr);
    if (os_haptic_enabled()) lv_obj_add_state(hsw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(hsw, haptic_en_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *kr = settings_row(c, settings_d(D_HAPTIC_KEYS));
    lv_obj_t *ksw = lv_switch_create(kr);
    if (os_haptic_keys_enabled()) lv_obj_add_state(ksw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(ksw, haptic_keys_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *sr = settings_row(c, settings_d(D_HAPTIC_STR));
    lv_obj_t *str = lv_slider_create(sr);
    lv_obj_set_width(str, 150);
    /* Include the default knob overhang and its pressed-state growth. */
    lv_obj_set_style_margin_hor(str, 16, LV_PART_MAIN);
    lv_slider_set_range(str, 0, 100);
    lv_slider_set_value(str, os_haptic_strength(), LV_ANIM_OFF);
    lv_obj_add_event_cb(str, haptic_str_cb, LV_EVENT_VALUE_CHANGED, NULL);

    settings_mirror_start(c);
}

/* --- sensors detail ---
 *
 * One row today, and a page rather than a row somewhere else because the
 * compass calibration is the first of a family: the IMU has an accelerometer
 * and a gyroscope behind it and neither has a home yet.
 *
 * It is not a button inside the Compass, where the app would open pointing at
 * the wrong wall until somebody found it and knew what it was for. Setup does
 * it once (os_setup) and this is where it is done again when it drifts -- near
 * a speaker magnet, say. */
/* The row has to be told, or it keeps saying "not calibrated" at somebody who
 * has just calibrated it and only corrects itself when the page is left and
 * reopened -- which reads as the calibration not having been saved. */
static lv_obj_t *s_cal_state;

static void cal_state_paint(void)
{
    if (!s_cal_state) return;
    const bool ok = os_magcal_is_calibrated();
    lv_label_set_text(s_cal_state, ok ? T(T_CAL_OK) : T(T_CAL_NONE));
    lv_obj_set_style_text_color(s_cal_state,
        lv_color_hex(ok ? 0x2f9e44 : 0x8a949e), LV_PART_MAIN);
}

static void cal_finished_cb(bool ok)
{
    (void)ok;
    cal_state_paint();
}

static void cal_again_cb(lv_event_t *e)
{
    (void)e;
    os_magcal_open(cal_finished_cb, false);
}

static void cal_row_gone(lv_event_t *e)
{
    (void)e;
    s_cal_state = NULL;   /* the page is being torn down; do not paint it later */
}

static void sensors_detail(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root);

    lv_obj_t *r = settings_row(c, T(T_COMPASS_CAL));
    s_cal_state = lv_label_create(r);
    lv_obj_add_event_cb(s_cal_state, cal_row_gone, LV_EVENT_DELETE, NULL);
    cal_state_paint();
    lv_obj_set_clickable(r, true);
    lv_obj_add_event_cb(r, cal_again_cb, LV_EVENT_CLICKED, NULL);
}

/* --- GNSS detail --- */

static void gps_en_cb(lv_event_t *e)
{
    svc_gnss_set_enabled(lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
}
static void restart_cb(lv_event_t *e)
{
    svc_gnss_restart((int)(intptr_t)lv_event_get_user_data(e));
}

static void gnss_detail(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root);

    lv_obj_t *er = settings_row(c, settings_d(D_GPS_EN));
    lv_obj_t *sw = lv_switch_create(er);
    settings_mirror_add(sw, MIRROR_SWITCH, rd_gps);
    if (svc_gnss_enabled()) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, gps_en_cb, LV_EVENT_VALUE_CHANGED, NULL);

    /* NO CONSTELLATION OR RATE PICKER.
     *
     * The L76K datasheet gives the module's defaults as GPS + BeiDou at 1 Hz,
     * and characterises no other rate and only two other constellation sets --
     * there is no specification anywhere for all three at once, which is what
     * this dropdown offered and defaulted to. LILYGO's own application sends
     * neither command and takes the receiver as it comes.
     *
     * Every setting here was a way to put the receiver into a state nobody had
     * measured, and each change restarted its positioning engine. Removing them
     * removes both. Restart stays: that one is a diagnostic, not a mode. */

    /* Live readout — this doubles as the field diagnostic when a fix won't come. */
    gnss_state_t st;
    svc_gnss_state(&st);
    char v[48];
    snprintf(v, sizeof(v), "%s  ·  %d/%d %s",
             svc_gnss_running() ? "on" : "idle",
             st.sats_used, st.sats_in_view,
             st.fix == GNSS_FIX_3D ? "3D" : st.fix == GNSS_FIX_2D ? "2D" : "-");
    settings_info_row(c, settings_d(D_GNSS_STATE), v);

    lv_obj_t *lbl = lv_label_create(c);
    lv_label_set_text(lbl, settings_d(D_RESTART));
    lv_obj_set_style_text_color(lbl, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    lv_obj_set_style_pad_top(lbl, 8, LV_PART_MAIN);
    settings_hint(c, settings_d(D_RESTART_HINT));

    lv_obj_t *br = lv_obj_create(c);
    lv_obj_set_width(br, LV_PCT(100));
    lv_obj_set_height(br, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(br, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(br, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(br, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(br, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_column(br, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(br, LV_FLEX_FLOW_ROW);
    lv_obj_set_scrollable(br, false);

    static const int MODES[] = {0, 1, 2, 3};
    const int LBL[] = {D_HOT, D_WARM, D_COLD, D_FACTORY};
    for (int i = 0; i < 4; i++) {
        lv_obj_t *b = lv_button_create(br);
        lv_obj_set_flex_grow(b, 1);
        lv_obj_set_style_bg_color(b, lv_color_hex(0x21262d), LV_PART_MAIN);
        lv_obj_set_style_radius(b, 10, LV_PART_MAIN);
        lv_obj_add_event_cb(b, restart_cb, LV_EVENT_CLICKED, (void *)(intptr_t)MODES[i]);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, settings_d(LBL[i]));
        lv_obj_center(l);
    }

    /* One line per mode, in the order somebody should try them. Four buttons
     * called Hot, Warm, Cold and Factory say nothing at all to anyone who has
     * not read a GNSS datasheet, and the person who needs them is by definition
     * the one whose receiver is not working. */
    const int HINTS[] = {D_RESTART_HOT, D_RESTART_WARM, D_RESTART_COLD,
                         D_RESTART_FACTORY};
    for (int i = 0; i < 4; i++) settings_hint(c, settings_d(HINTS[i]));

    settings_mirror_start(c);
}

/* --- Maps detail --- */

#define MAPS_ROOT "/sdcard/maps"

/* WHICH ZOOM LEVELS THE CARD HOLDS, which is both cheaper and more useful
 * than a size in megabytes.
 *
 * Adding up bytes means a stat() of every tile, and on a card holding close
 * to a million tiles this screen would never open -- for a number nobody can
 * act on.
 * What matters when you are about to leave signal is which zooms you have.
 *
 * A tile lives at maps/<source>/<z>/<x>/<y>, so the levels are the immediate
 * subdirectories of the source: about twenty readdir entries, no recursion,
 * no stat of a single tile. Writes "z2 – z16 · 9" into `out`, or an empty
 * string when there is nothing cached. */
static void tile_zooms(const char *dir, char *out, size_t cap)
{
    out[0] = '\0';
    DIR *d = opendir(dir);
    if (!d) return;

    int lo = 99, hi = -1, n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        char *end = NULL;
        const long z = strtol(e->d_name, &end, 10);
        /* A directory whose whole name is a number. Anything else in here is
         * not a zoom level and must not widen the range. */
        if (end == e->d_name || *end != '\0' || z < 0 || z > 30) continue;
        if ((int)z < lo) lo = (int)z;
        if ((int)z > hi) hi = (int)z;
        n++;
    }
    closedir(d);
    if (n == 0) return;
    if (lo == hi) snprintf(out, cap, "z%d", lo);
    else          snprintf(out, cap, "z%d \xE2\x80\x93 z%d  \xC2\xB7  %d", lo, hi, n);
}

static lv_obj_t *s_url_ta;
static lv_obj_t *s_key_ta;

static void dl_en_cb(lv_event_t *e)
{
    svc_tiles_set_enabled(lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
}
static void dl_extended_cb(lv_event_t *e)
{
    svc_tiles_set_extended(lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
}
static void url_done_cb(lv_event_t *e)
{
    svc_tiles_set_url(lv_textarea_get_text(lv_event_get_target(e)));
}
static void tile_source_cb(lv_event_t *e)
{
    char source[TILES_SRC_MAX];
    lv_dropdown_get_selected_str(lv_event_get_target(e), source, sizeof source);
    svc_tiles_set_source(source);
}
static void key_done_cb(lv_event_t *e)
{
    svc_tiles_set_apikey(lv_textarea_get_text(lv_event_get_target(e)));
}

/* Depth-first delete of the cached tree for the active source. */
static void rm_tree(const char *dir, int depth)
{
    if (depth > 4) return;
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        char sub[512];
        if (snprintf(sub, sizeof(sub), "%s/%s", dir, e->d_name) >= (int)sizeof(sub)) continue;
        struct stat st;
        if (stat(sub, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) rm_tree(sub, depth + 1);
        else remove(sub);
    }
    closedir(d);
    rmdir(dir);
}

static void clear_tiles_cb(lv_event_t *e)
{
    lv_obj_t *btn = lv_event_get_target(e);
    lv_obj_t *lbl = lv_obj_get_child(btn, 0);
    /* This can delete tiles the user put there by hand, so make it deliberate. */
    if (!lv_obj_has_state(btn, LV_STATE_USER_1)) {
        lv_obj_add_state(btn, LV_STATE_USER_1);
        lv_obj_set_style_bg_color(btn, lv_color_hex(0xda3633), LV_PART_MAIN);
        lv_label_set_text(lbl, settings_d(D_CLEAR_OK));
        return;
    }
    char dir[320];
    snprintf(dir, sizeof(dir), "%s/%s", MAPS_ROOT, svc_tiles_source());
    rm_tree(dir, 0);
    os_view_pop();
}

static void maps_detail(lv_obj_t *root)
{
    lv_obj_t *c = settings_detail_root(root);

    if (!board_sd_mounted()) { settings_info_row(c, "microSD", settings_d(D_SD_NONE)); return; }

    /* The default cache source exists before its first tile is downloaded. */
    char sources[256] = TILES_DEFAULT_SOURCE;
    int nsrc = 1;
    unsigned selected = 0;
    if (strcmp(svc_tiles_source(), TILES_DEFAULT_SOURCE)) {
        strlcat(sources, "\n", sizeof sources);
        strlcat(sources, svc_tiles_source(), sizeof sources);
        selected = nsrc++;
    }
    DIR *d = opendir(MAPS_ROOT);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL && nsrc < 6) {
            if (e->d_name[0] == '.' || !strcmp(e->d_name, TILES_DEFAULT_SOURCE) ||
                !strcmp(e->d_name, svc_tiles_source()) || strlen(e->d_name) >= TILES_SRC_MAX) continue;
            char sub[320];
            snprintf(sub, sizeof(sub), "%s/%s", MAPS_ROOT, e->d_name);
            struct stat st;
            if (stat(sub, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
            if (nsrc) strlcat(sources, "\n", sizeof(sources));
            strlcat(sources, e->d_name, sizeof(sources));
            nsrc++;
        }
        closedir(d);
    }

    lv_obj_t *sr = settings_row(c, settings_d(D_TILE_SRC));
    lv_obj_t *dd = settings_dropdown(sr, 150);
    settings_dropdown_options(dd, sources);
    lv_dropdown_set_selected(dd, selected);
    lv_obj_add_event_cb(dd, tile_source_cb, LV_EVENT_VALUE_CHANGED, NULL);

    char v[64];
    char zdir[256];
    snprintf(zdir, sizeof zdir, "%s/%s", MAPS_ROOT, svc_tiles_source());
    tile_zooms(zdir, v, sizeof v);
    settings_info_row(c, settings_d(D_TILE_USED), v[0] ? v : "—");

    /* --- downloads --- */

    lv_obj_t *dr = settings_row(c, settings_d(D_DL));
    lv_obj_t *dsw = lv_switch_create(dr);
    if (svc_tiles_enabled()) lv_obj_add_state(dsw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(dsw, dl_en_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *er = settings_row(c, settings_d(D_DL_EXTENDED));
    lv_obj_t *esw = lv_switch_create(er);
    /* Leave the standard switch target intact; wrap longer translations. */
    lv_obj_t *el = lv_obj_get_child(er, 0);
    lv_obj_set_flex_grow(el, 1);
    lv_label_set_long_mode(el, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(el, 0);
    if (svc_tiles_extended()) lv_obj_add_state(esw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(esw, dl_extended_cb, LV_EVENT_VALUE_CHANGED, NULL);
    settings_hint(c, settings_d(D_DL_EXTENDED_NOTE));

    lv_obj_t *ul = lv_label_create(c);
    lv_label_set_text(ul, settings_d(D_DL_URL));
    lv_obj_set_style_text_color(ul, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    lv_obj_set_style_pad_top(ul, 6, LV_PART_MAIN);

    s_url_ta = lv_textarea_create(c);
    lv_obj_set_width(s_url_ta, LV_PCT(100));
    lv_textarea_set_one_line(s_url_ta, true);
    lv_textarea_set_placeholder_text(s_url_ta, "https://…/{z}/{x}/{y}.jpg");
    lv_textarea_set_text(s_url_ta, svc_tiles_url());
    lv_obj_add_event_cb(s_url_ta, url_done_cb, LV_EVENT_DEFOCUSED, NULL);
    os_input_bind(s_url_ta);

    lv_obj_t *kl = lv_label_create(c);
    lv_label_set_text(kl, settings_d(D_DL_KEY));
    lv_obj_set_style_text_color(kl, lv_color_hex(0xe6edf3), LV_PART_MAIN);

    s_key_ta = lv_textarea_create(c);
    lv_obj_set_width(s_key_ta, LV_PCT(100));
    lv_textarea_set_one_line(s_key_ta, true);
    lv_textarea_set_placeholder_text(s_key_ta, "{apikey}");
    lv_textarea_set_text(s_key_ta, svc_tiles_apikey());
    lv_obj_add_event_cb(s_key_ta, key_done_cb, LV_EVENT_DEFOCUSED, NULL);
    os_input_bind(s_key_ta);

    tiles_stats_t ts;
    svc_tiles_stats(&ts);
    char sv[48];
    snprintf(sv, sizeof(sv), "%d / %d / %d", ts.pending, ts.done, ts.failed + ts.rejected);
    settings_info_row(c, settings_d(D_DL_STATS), sv);

    lv_obj_t *clr = lv_button_create(c);
    lv_obj_set_width(clr, LV_PCT(100));
    lv_obj_set_style_bg_color(clr, lv_color_hex(0x8e2a2a), LV_PART_MAIN);
    lv_obj_set_style_radius(clr, 10, LV_PART_MAIN);
    lv_obj_add_event_cb(clr, clear_tiles_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *cl = lv_label_create(clr);
    lv_label_set_text_fmt(cl, "%s  %s", LV_SYMBOL_TRASH, settings_d(D_CLEAR));
    lv_obj_center(cl);

    lv_obj_t *hint = lv_label_create(c);
    lv_label_set_text(hint, settings_d(D_DL_NOTE));
    lv_label_set_long_mode(hint, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(hint, LV_PCT(100));
    lv_obj_set_style_text_color(hint, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_set_style_pad_ver(hint, 8, LV_PART_MAIN);
}

/* --- the section list --- */

typedef struct {
    int          title;
    const char  *icon;
    uint32_t     color;
    void       (*build)(lv_obj_t *root);
    /* Live summary below the row title, e.g. "Sí", "Sin conexión". */
    const char *(*status)(void);
    /* A switch in the row itself instead of a drill-in, for a setting that
     * is a plain on/off with nothing behind it (inline_switch()). build must
     * be NULL. */
    bool         inline_toggle;
} section_t;

static const char *st_onoff(bool on) { return on ? T(T_ON) : T(T_OFF2); }
static const char *st_bt(void)    { return st_onoff(os_radio_on(OS_RADIO_BT)); }
static const char *st_rid(void)   { return st_onoff(os_radio_on(OS_RADIO_RID)); }
static const char *st_mesh(void)  { return st_onoff(os_radio_on(OS_RADIO_MESH)); }
static const char *st_gnss(void) { return st_onoff(svc_gnss_enabled()); }

/* ADS-B: on or off, for this session (svc_adsb.h). Not among the radios: it is
 * no radio of its own, it borrows Meshtastic's LR2021 and gives way to apps. */
static int  rd_adsb(void) { return svc_adsb_running(); }
static void adsb_toggle_cb(lv_event_t *e)
{
    if (lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED)) svc_adsb_start();
    else svc_adsb_stop();
}

/* PRESENT OR NOT, on the list row, because that is the question somebody has
 * when a scanner is showing addresses instead of names. */
/* WHICH ONE IS CARRYING THE TRAFFIC, on the row itself. "Conectado" was true
 * of the cable and said nothing about the radio, and now one row stands for
 * both. */
static const char *st_net(void)
{
    net_status_t n;
    svc_net_get(&n);
    if (!n.connected) return settings_d(D_NO_CONN);
    return n.backend == NET_BACKEND_ETH ? settings_d(D_ETH) : settings_d(D_WIFI);
}

/* Grouped the way a phone groups them: what the device is talking to first,
 * then the device itself, then the sensors, then the dangerous end. A single
 * flat list with "Background services" buried in it made the radios the
 * hardest thing to find and the most often wanted. */
static const section_t SECTIONS[] = {
    /* connections */
    {T_S_AIR,    AETHER_SYM_AIRPLANE,    0xe3902b, NULL,           NULL,     true},
    /* ONE ROW FOR BOTH TRANSPORTS. With Wi-Fi and Ethernet as separate
     * entries, "am I online, and over what" would be a question answered by
     * visiting two screens and comparing. Red holds both, and the co-processor with
     * them: it is the chip one of the two runs on, and nowhere else in Settings
     * is it anything but an orphan. */
    /* Vendors live here too: the tables come off the network and the
     * screen's whole failure mode is "no connection". A row that says
     * "not installed" three sections away from the thing that installs it is a
     * row nobody connects to the cause. */
    {T_NETWORK,  AETHER_SYM_ETHERNET,    0x1f9e6e, settings_net_detail, st_net, false},
    {T_S_BT,     AETHER_SYM_BT_ON,       0x4c8dff, settings_bt_detail,      st_bt, false},
    {T_S_RID,    AETHER_SYM_REMOTEID,    0x2f9e44, settings_rid_detail,     st_rid, false},
    {T_S_MESH,   AETHER_SYM_MESH,        0x7048e8, settings_mesh_detail,    st_mesh, false},
    /* the device */
    {T_DISPLAY,  AETHER_SYM_DISPLAY,     0xe3902b, display_detail, NULL, false},
    {T_DATETIME, AETHER_SYM_CLOCK,       0x1f6feb, datetime_detail, NULL, false},
    {T_SOUND,    AETHER_SYM_VOLUME,      0xe5484d, sound_detail, NULL, false},
    {T_POWER,    AETHER_SYM_BATTERY,     0x2f9e44, battery_detail, NULL, false},
    {T_HOME,     AETHER_SYM_WALLPAPER,   0x7048e8, home_detail, NULL, false},
    {T_LOCK,     AETHER_SYM_LOCK,        0xd29922, lock_detail, NULL, false},
    {T_LANGUAGE, AETHER_SYM_LANGUAGE,    0x1f6feb, language_detail, NULL, false},
    {T_NOTIFS,   AETHER_SYM_BELL,        0xe5484d, notifs_detail, NULL, false},
    {T_STORAGE,  AETHER_SYM_SDCARD,      0x1f9e6e, storage_detail, NULL, false},
    {T_KEYBOARD, AETHER_SYM_KEYBOARD,    0x7d8590, keyboard_detail, st_kbd, false},
    {T_GNSS,     AETHER_SYM_GPS,         0x1f6feb, gnss_detail,    st_gnss, false},
    {T_SENSORS,  AETHER_SYM_COMPASS,     0xe3902b, sensors_detail, NULL, false},
    {T_MAPS,     AETHER_SYM_MAPS,        0x2f9e44, maps_detail, NULL, false},
    {T_ABOUT,    AETHER_SYM_INFO,        0x7d8590, about_detail, NULL, false},
    {T_RESET,    AETHER_SYM_WARNING,     0xda3633, reset_detail, NULL, false},
#if SETTINGS_HAS_ANTENNA_SELECTOR
    /* Last in the table so the indices above keep their meaning; it is shown
     * among the connections (on_create). V1 only. */
    {T_S_ANT,    AETHER_SYM_SUBGHZ,      0x9b7bff, settings_antenna_detail, settings_antenna_status, false},
#endif
    /* Last, so the indices above keep their meaning; shown with Location and
     * maps, and only where an LR2021 can hear 1090 MHz (on_create). */
    {T_S_ADSB,   AETHER_SYM_ADSB,        0x1a8a7d, NULL,           NULL,     true},
};
#define SECTION_COUNT ((int)(sizeof(SECTIONS) / sizeof(SECTIONS[0])))
#define SECTION_ADSB  (SECTION_COUNT - 1)

/* The handler and the reader behind an inline switch, so it follows the
 * control centre while the list is open. */
static void inline_switch(const section_t *s, lv_event_cb_t *cb, int (**read)(void))
{
    if (s->title == T_S_ADSB) { *cb = adsb_toggle_cb; *read = rd_adsb; return; }
    *cb = settings_airplane_cb;
    *read = settings_rd_air;
}

static void section_cb(lv_event_t *e)
{
    const section_t *s = (const section_t *)lv_event_get_user_data(e);
    os_view_t v = {.on_create = s->build, .on_destroy = NULL};
    os_view_push(&v);
}

/* See app_settings.h. The same push section_cb makes, chosen by title rather
 * than by a position that changes every time a row is added. */
void app_settings_open_section(const char *name)
{
    if (name == NULL) return;
    for (int i = 0; i < SECTION_COUNT; i++) {
        if (SECTIONS[i].build == NULL) continue;
        if (strcmp(T(SECTIONS[i].title), name) != 0) continue;
        os_view_t v = {.on_create = SECTIONS[i].build, .on_destroy = NULL};
        os_view_push(&v);
        return;
    }
}

static lv_obj_t *add_list_row(lv_obj_t *card, const section_t *s, bool last)
{
    lv_obj_t *r = lv_obj_create(card);
    lv_obj_set_size(r, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_scrollable(r, false);
    if (!s->inline_toggle)
        lv_obj_add_event_cb(r, section_cb, LV_EVENT_CLICKED, (void *)s);
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(r, last ? 0 : 1, 0);
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_color(r, lv_color_hex(0x282f39), 0);
    lv_obj_set_style_radius(r, 0, 0);
    lv_obj_set_style_pad_hor(r, 4, 0);
    lv_obj_set_style_pad_ver(r, 8, 0);
    lv_obj_set_style_pad_column(r, 20, 0);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *icon = lv_obj_create(r);
    lv_obj_set_size(icon, 56, 56);
    lv_obj_set_scrollable(icon, false);
    lv_obj_set_clickable(icon, false);
    lv_obj_set_style_bg_color(icon, lv_color_hex(s->color), 0);
    lv_obj_set_style_border_width(icon, 0, 0);
    lv_obj_set_style_radius(icon, 14, 0);
    lv_obj_t *glyph = lv_label_create(icon);
    lv_label_set_text(glyph, s->icon);
    lv_obj_set_style_text_font(glyph, &aether_icons_28, 0);
    lv_obj_set_style_text_color(glyph, lv_color_hex(0xffffff), 0);
    lv_obj_center(glyph);
    lv_obj_t *copy = lv_obj_create(r);
    lv_obj_set_size(copy, 0, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(copy, 1);
    lv_obj_set_scrollable(copy, false);
    lv_obj_set_clickable(copy, false);
    lv_obj_set_style_bg_opa(copy, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(copy, 0, 0);
    lv_obj_set_style_pad_all(copy, 0, 0);
    lv_obj_set_style_pad_row(copy, 4, 0);
    lv_obj_set_flex_flow(copy, LV_FLEX_FLOW_COLUMN);
    lv_obj_t *label = lv_label_create(copy);
    lv_label_set_text(label, T(s->title));
    lv_obj_set_width(label, LV_PCT(100));
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_font(label, &aether_font_26, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(0xe6edf3), 0);
    if (s->status) {
        lv_obj_t *status = lv_label_create(copy);
        lv_label_set_text(status, s->status());
        lv_obj_set_width(status, LV_PCT(100));
        lv_label_set_long_mode(status, LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_style_text_font(status, &aether_font_20, 0);
        lv_obj_set_style_text_color(status, lv_color_hex(0x8b949e), 0);
        settings_mirror_add_text(status, s->status);
    }
    if (s->inline_toggle) {
        lv_obj_t *sw = lv_switch_create(r);
        lv_event_cb_t cb;
        int (*read)(void);
        inline_switch(s, &cb, &read);
        if (read() != 0) lv_obj_add_state(sw, LV_STATE_CHECKED);
        lv_obj_add_event_cb(sw, cb, LV_EVENT_VALUE_CHANGED, NULL);
        settings_mirror_add(sw, MIRROR_SWITCH, read);
    } else {
        lv_obj_t *chev = lv_label_create(r);
        lv_label_set_text(chev, LV_SYMBOL_RIGHT);
        lv_obj_set_style_text_font(chev, &aether_font_26, 0);
        lv_obj_set_style_text_color(chev, lv_color_hex(0x677382), 0);
    }
    return r;
}
/* Resize existing rows so rotation preserves callbacks, live mirrors and scroll. */
static void home_card_layout(lv_event_t *e)
{
    lv_obj_t *card = lv_event_get_current_target(e);
    bool wide = lv_display_get_horizontal_resolution(NULL) >
                lv_display_get_vertical_resolution(NULL);
    int count = (int)lv_obj_get_child_count(card);
    int width = lv_obj_get_content_width(card);
    if (width <= 0) return;
    if (wide) width = (width - 24) / 2;
    int last_band = wide ? ((count - 1) / 2) * 2 : count - 1;
    for (int i = 0; i < count; ++i) {
        lv_obj_t *row = lv_obj_get_child(card, i);
        lv_obj_set_width(row, width);
        lv_obj_set_style_border_width(row, i >= last_band ? 0 : 1, LV_PART_MAIN);
    }
}

static void home_group(lv_obj_t *root, int title, const int *indices, int count)
{
    lv_obj_t *heading = lv_label_create(root);
    lv_label_set_text(heading, T(title));
    lv_obj_set_width(heading, LV_PCT(100));
    lv_obj_set_style_text_font(heading, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(heading, lv_color_hex(0x8b949e), LV_PART_MAIN);
    lv_obj_set_style_pad_top(heading, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_left(heading, 8, LV_PART_MAIN);

    lv_obj_t *card = settings_card(root);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_column(card, 24, LV_PART_MAIN);
    for (int i = 0; i < count; ++i)
        add_list_row(card, &SECTIONS[indices[i]], i == count - 1);
    lv_obj_add_event_cb(card, home_card_layout, LV_EVENT_SIZE_CHANGED, NULL);
}

static lv_obj_t *s_settings_root;

static void on_create(lv_obj_t *root)
{
    s_settings_root = root;
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 16, LV_PART_MAIN);
    os_corner_list_end(root, 16);
    lv_obj_set_style_pad_row(root, 12, LV_PART_MAIN);
    lv_obj_set_scrollable(root, true);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);

    lv_obj_t *dev = lv_label_create(root);
    lv_label_set_text(dev, os_setup_device_name());
    lv_obj_set_width(dev, LV_PCT(100));
    lv_label_set_long_mode(dev, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(dev, &aether_font_32, LV_PART_MAIN);
    lv_obj_set_style_text_color(dev, lv_color_hex(0xffffff), LV_PART_MAIN);

    static const int connectivity[] = {0, 1, 2, 3, 4};
    static const int appearance[] = {5, 7, 9};
    static const int preferences[] = {10, 12, 11, 6, 14};
    static const int location[] = {15, 16, 17, SECTION_ADSB};
    static const int system[] = {8, 13, 18, 19};
#if SETTINGS_HAS_ANTENNA_SELECTOR
    /* After Network: the antenna the LoRa radio uses, on V1 only. */
    static const int connectivity_ant[] = {0, 1, 20, 2, 3, 4};
    if (settings_antenna_present()) home_group(root, T_CONNECTIONS, connectivity_ant, 6);
    else
#endif
    home_group(root, T_CONNECTIONS, connectivity, 5);
    home_group(root, T_GROUP_APPEARANCE, appearance, 3);
    home_group(root, T_GROUP_PREFS, preferences, 5);
    home_group(root, T_GROUP_LOCATION, location, svc_adsb_available() ? 4 : 3);
    home_group(root, T_GROUP_SYSTEM, system, 4);
    lv_obj_update_layout(root);
    settings_mirror_start(root);
    s_root_mirror_n = s_mirror_n;
    memcpy(s_root_mirror, s_mirror, sizeof s_root_mirror);
}

static void settings_on_resume(void)
{
    if (!s_settings_root) return;
    s_mirror_n = s_root_mirror_n;
    memcpy(s_mirror, s_root_mirror, sizeof s_mirror);
    if (s_mirror_timer) lv_timer_delete(s_mirror_timer);
    mirror_apply(NULL);
    s_mirror_timer = lv_timer_create(mirror_apply, 400, NULL);
}

static void settings_on_destroy(void)
{
    s_settings_root = NULL;
    s_root_mirror_n = 0;
}

static const os_app_t SETTINGS_APP = {
    .id = "settings",
    .name = settings_name,
    .icon = AETHER_SYM_SETTINGS,
    .color = 0x8a949e,
    .on_create = on_create,
    .on_destroy = settings_on_destroy,
    .on_resume = settings_on_resume,
};

void app_settings_register(void) { os_app_register(&SETTINGS_APP); }
