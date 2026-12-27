#include "os_ctrl.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "nvs.h"
#include "os_audio.h"
#include "os_i18n.h"
#include "os_notify.h"
#include "os_palette.h"
#include "os_power.h"
#include "os_screenshot.h"
#include "os_nowplaying.h"
#include "os_ui.h"
#ifdef OS_CTRL_VOLUME_KEYS
#include "os_volume.h"
#endif
#include "aether_icons.h"
#include "aether_font.h"
#include "os_svc.h"
#include "board.h"
#include "svc_air.h"
#include "svc_gnss.h"

#include "os_ctrl_i18n_L.inc"

static const char *T(int id)
{
    const char *s = L_STR[os_i18n_lang()][id];
    return s ? s : L_STR[OS_LANG_EN][id];
}

/* Defined below with the grid, declared here because the callbacks come first. */
static void style_tile(lv_obj_t *cell, const char *icon, const char *text, bool on, uint32_t color);
static lv_obj_t *make_tile_ud(lv_obj_t *grid, lv_event_cb_t cb, const void *ud);

/* --- tiles --- */

static void refresh_ringer(lv_obj_t *tile)
{
    switch (os_audio_ringer()) {
    case OS_RINGER_VIBRATE:
        style_tile(tile, AETHER_SYM_VIBRATE, T(L_VIBRATE), true, 0xb8860b);
        break;
    case OS_RINGER_SILENT:
        style_tile(tile, AETHER_SYM_SILENT, T(L_SILENT), true, OS_C_FAINT);
        break;
        /* THE SAME ICON AS SOUND, AND A DIFFERENT WORD. There is no glyph for
         * "sound but no buzz" and inventing one would be a symbol nobody could
         * read; the tile has a label for exactly this. The colour stays too --
         * both of these are modes in which the device will make a noise, which
         * is what the colour is telling you at a glance. */
    case OS_RINGER_SOUND_ONLY:
        style_tile(tile, AETHER_SYM_VOLUME, T(L_SOUND_ONLY), true, OS_C_BLUE);
        break;
    default:
        style_tile(tile, AETHER_SYM_VOLUME, T(L_SOUND), true, OS_C_BLUE);
        break;
    }
}

static void ringer_cb(lv_event_t *e)
{
    os_audio_cycle_ringer();
    refresh_ringer(lv_obj_get_parent(lv_event_get_target(e)));
}
/* Every radio tile, restyled from the truth.
 *
 * A callback that restyles only the tile it was on was fine while the toggles
 * were independent. They are not: the C6 runs one mode, so switching Wi-Fi on
 * puts Remote ID (and with it the Traffic tile) out, and airplane mode puts
 * all four radios out. The tile you did not touch has to change too, or the
 * grid shows a state the device is not in. Meshtastic and air traffic also
 * change under an open shade -- an app takes the LR2021 -- so a timer re-reads
 * them while it is open. */
static lv_obj_t *s_t_traffic, *s_t_wifi, *s_t_bt, *s_t_mesh, *s_t_air;
static lv_timer_t *s_tile_timer;
static bool s_rotation_visible;

static bool rotation_available(void)
{
    return !os_ui_keyboard_landscape() || !board_keyboard_present();
}

static void refresh_radios(void)
{
    /* ONE TILE FOR AIR TRAFFIC: on while anything listens -- Remote ID, the
     * LR2021's choice, or both -- and amber while an app holds the LR2021. */
    if (s_t_traffic) {
        const bool on = os_radio_on(OS_RADIO_RID) || svc_air_lr() != SVC_AIR_LR_OFF;
        const bool paused = svc_air_lr_state() == SVC_AIR_BUSY;
        style_tile(
            s_t_traffic, AETHER_SYM_ADSB, T(paused ? L_PAUSED : L_TRAFFIC), on, paused ? 0x9a6a00 : 0x1a8a7d);
    }
    if (s_t_wifi) {
        style_tile(s_t_wifi, AETHER_SYM_WIFI_ON, T(L_WIFI), os_radio_on(OS_RADIO_WIFI), OS_C_BLUE);
    }
    if (s_t_bt) {
        style_tile(s_t_bt, AETHER_SYM_BT_ON, T(L_BT), os_radio_on(OS_RADIO_BT), OS_C_BLUE);
    }
    /* ON IS NOT IN USE. Switched on with its LR2021 lent out, Meshtastic is
     * deaf and silent, and the tile says so in amber rather than in the same
     * violet as a node that is listening. A tap still switches it off. */
    if (s_t_mesh) {
        const bool on = os_radio_on(OS_RADIO_MESH);
        const bool paused = on && board_lora_lent();
        style_tile(
            s_t_mesh, AETHER_SYM_MESH, T(paused ? L_PAUSED : L_MESH), on, paused ? 0x9a6a00 : 0x7048e8);
    }
    if (s_t_air) {
        style_tile(s_t_air, AETHER_SYM_AIRPLANE, T(L_AIRPLANE), os_airplane(), OS_C_WARN);
    }
}

static void tile_timer_cb(lv_timer_t *t)
{
    (void)t;
    if (s_rotation_visible != rotation_available()) {
        os_notify_reflow_shade();
    } else {
        refresh_radios();
    }
}

/* The tiles go with the shade; so do the pointers and the timer. */
static void grid_deleted(lv_event_t *e)
{
    (void)e;
    if (s_tile_timer) {
        lv_timer_delete(s_tile_timer);
    }
    s_tile_timer = NULL;
    s_t_traffic = s_t_wifi = s_t_bt = s_t_mesh = s_t_air = NULL;
}

/* Off: everything that was listening stops, and is remembered for this
 * session. On: it comes back -- Remote ID and, where there is an LR2021, its
 * last choice, ADS-B before any. What to listen to is chosen in the app. */
static bool s_traffic_rid = true;
static svc_air_lr_t s_traffic_lr = SVC_AIR_LR_COUNT;     /* not yet: the service's last */

static void traffic_cb(lv_event_t *e)
{
    (void)e;
    const bool rid = os_radio_on(OS_RADIO_RID);
    const svc_air_lr_t lr = svc_air_lr();
    if (rid || lr != SVC_AIR_LR_OFF) {
        s_traffic_rid = rid;
        s_traffic_lr = lr;
        if (rid) {
            os_radio_set(OS_RADIO_RID, false);
        }
        svc_air_set_lr(SVC_AIR_LR_OFF);
    } else {
        const svc_air_lr_t back = s_traffic_lr == SVC_AIR_LR_COUNT ? svc_air_lr_last() : s_traffic_lr;
        if (s_traffic_rid || back == SVC_AIR_LR_OFF || !svc_air_lr_available()) {
            os_radio_set(OS_RADIO_RID, true);
        }
        if (svc_air_lr_available()) {
            svc_air_set_lr(back);
        }
    }
    refresh_radios();
}

static void gps_cb(lv_event_t *e)
{
    bool on = !svc_gnss_enabled();
    svc_gnss_set_enabled(on);
    style_tile(lv_obj_get_parent(lv_event_get_target(e)), AETHER_SYM_GPS, T(L_GPS), on, OS_C_BLUE);
}

static lv_obj_t *make_grid(lv_obj_t *box)
{
    lv_obj_t *g = lv_obj_create(box);
    lv_obj_set_width(g, LV_PCT(100));
    lv_obj_set_height(g, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(g, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(g, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(g, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(g, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_column(g, 0, LV_PART_MAIN);
    /* One wrapping row rather than hand-built pairs: the column count changes
     * with the orientation, and a fixed two-per-row cannot follow it. */
    lv_obj_set_flex_flow(g, LV_FLEX_FLOW_ROW_WRAP);
    /* Centre along the row, so a last row that is not full sits under the
     * middle of the ones above instead of hanging off the left edge. A full
     * row is unaffected — it has no slack to distribute. */
    /* Align the icons even when a translated caption wraps. */
    lv_obj_set_flex_align(g, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_scrollable(g, false);
    return g;
}

/* --- the grid: round button with an icon, followed by a caption -------- */
#define TILE_D 56                    /* the circle */

static void size_tiles(lv_obj_t *grid)
{
    const uint32_t count = lv_obj_get_child_count(grid);
    const bool wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    /* Fit all nine controls in two portrait rows or one landscape row. */
    const int cols = (wide ? 8 : 4) + (count > 8);
    for (uint32_t i = 0; i < count; i++) {
        lv_obj_set_width(lv_obj_get_child(grid, i), LV_PCT(100 / cols - 1));
    }
}

static void style_tile(lv_obj_t *cell, const char *icon, const char *text, bool on, uint32_t color)
{
    lv_obj_t *btn = lv_obj_get_child(cell, 0);
    lv_obj_t *ic = lv_obj_get_child(btn, 0);
    lv_obj_t *tx = lv_obj_get_child(cell, 1);
    lv_obj_set_style_bg_color(btn, lv_color_hex(on ? color : OS_C_BTN), LV_PART_MAIN);
    lv_label_set_text(ic, icon);
    lv_obj_set_style_text_color(ic, lv_color_hex(on ? OS_C_WHITE : OS_C_DIM), LV_PART_MAIN);
    lv_label_set_text(tx, text);
    /* The caption stays legible whichever way the circle went: dimming it with
     * the button made the off state hard to read at this size. */
    lv_obj_set_style_text_color(tx, lv_color_hex(on ? OS_C_TEXT : OS_C_DIM), LV_PART_MAIN);
}

static lv_obj_t *make_tile_ud(lv_obj_t *grid, lv_event_cb_t cb, const void *ud)
{
    lv_obj_t *cell = lv_obj_create(grid);
    lv_obj_set_height(cell, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(cell, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(cell, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(cell, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(cell, 5, LV_PART_MAIN);
    lv_obj_set_flex_flow(cell, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(cell, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    /* Not clickable: a clickable container eats the press meant for the button
     * inside it — the same trap the scanner list rows fell into. */
    lv_obj_set_scrollable(cell, false);
    lv_obj_set_clickable(cell, false);

    lv_obj_t *btn = lv_button_create(cell);
    lv_obj_set_size(btn, TILE_D, TILE_D);
    lv_obj_set_style_radius(btn, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(btn, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(btn, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(btn, 0, LV_PART_MAIN);
    if (cb) {
        lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, (void *)ud);
    }

    lv_obj_t *ic = lv_label_create(btn);
    lv_obj_set_style_text_font(ic, &aether_icons_20, LV_PART_MAIN);
    lv_obj_center(ic);

    lv_obj_t *tx = lv_label_create(cell);
    lv_obj_set_style_text_font(tx, &aether_font_16, LV_PART_MAIN);
    lv_label_set_long_mode(tx, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(tx, LV_PCT(100));
    lv_obj_set_style_text_align(tx, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    return cell;
}

static lv_obj_t *make_tile(lv_obj_t *grid, lv_event_cb_t cb)
{
    return make_tile_ud(grid, cb, NULL);
}

/* A tile whose icon comes from the Aether set rather than LVGL's built-ins.
 * The shade lives on lv_layer_top(), which does not inherit the theme font, so
 * the glyph has to be named here or it draws a box. */
static lv_obj_t *make_radio_tile(lv_obj_t *row, lv_event_cb_t cb, os_radio_t r)
{
    return make_tile_ud(row, cb, (void *)(uintptr_t)r);
}

static void radio_cb(lv_event_t *e)
{
    os_radio_t r = (os_radio_t)(uintptr_t)lv_event_get_user_data(e);
    os_radio_set(r, !os_radio_on(r));
    refresh_radios();
}

static void airplane_cb(lv_event_t *e)
{
    (void)e;
    os_airplane_set(!os_airplane());
    refresh_radios();
}

static void brightness_cb(lv_event_t *e)
{
    os_power_set_brightness((int)lv_slider_get_value(lv_event_get_target(e)));
}
static void volume_cb(lv_event_t *e)
{
    os_audio_set_volume((int)lv_slider_get_value(lv_event_get_target(e)));
}

static lv_obj_t *make_slider(lv_obj_t *box, const char *icon, int value, lv_event_cb_t cb)
{
    lv_obj_t *r = lv_obj_create(box);
    lv_obj_set_width(r, LV_PCT(100));
    lv_obj_set_height(r, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(r, lv_color_hex(OS_C_CARD), LV_PART_MAIN);
    lv_obj_set_style_border_width(r, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(r, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_all(r, 11, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(r, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_right(r, 26, LV_PART_MAIN);
    /* Leave 10 px of visible gap after the knob's 25 px pressed overhang. */
    lv_obj_set_style_pad_column(r, 36, LV_PART_MAIN);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(r, false);

    lv_obj_t *ic = lv_label_create(r);
    lv_label_set_text(ic, icon);
    lv_obj_set_style_text_color(ic, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);

    lv_obj_t *sl = lv_slider_create(r);
    lv_obj_set_flex_grow(sl, 1);
    /* LVGL'S DEFAULT SLIDER IS ABOUT TEN PIXELS TALL, which on a 2x display is
     * five device-independent pixels of target. Reported as the sliders being
     * slow and often ignoring a touch: they were not slow, they were being
     * missed. A taller track, a knob big enough to see, and an extended click
     * area so the grab does not have to be precise. */
    lv_obj_set_height(sl, 28);
    lv_obj_set_style_radius(sl, 14, LV_PART_MAIN);
    lv_obj_set_style_radius(sl, 14, LV_PART_INDICATOR);
    lv_obj_set_style_pad_all(sl, 8, LV_PART_KNOB);   /* knob grows with padding */
    /* The knob extends 14 + 8 px past either track endpoint, plus 3 px
     * while pressed. The row padding reserves the horizontal overhang. */
    lv_obj_set_style_margin_ver(sl, 12, LV_PART_MAIN);
    lv_obj_set_ext_click_area(sl, 20);
    lv_slider_set_range(sl, 0, 100);
    lv_slider_set_value(sl, value, LV_ANIM_OFF);
    lv_obj_add_event_cb(sl, cb, LV_EVENT_VALUE_CHANGED, NULL);
    return r;
}

/* Five seconds, and the shade closes first: otherwise every screenshot would
 * be a picture of the control centre. */
static void shot_cb(lv_event_t *e)
{
    (void)e;
    os_screenshot_request(5);
    os_notify_toggle_shade();     /* get out of the way of our own capture */
}

static void rotate_cb(lv_event_t *e)
{
    (void)e;
    if (rotation_available()) {
        os_notify_toggle_shade();
        os_ui_set_rotation_mode(os_ui_rotation_applied() % 180 == 0 ? 90 : 0);
    }
}

static void media_visibility_cb(lv_event_t *e)
{
    (void)e;
    os_notify_reflow_shade();
}

const char *os_ctrl_item_name(os_ctrl_item_t item)
{
    static const int labels[] = {
        L_WIFI, L_BT, L_MESH, L_GPS, L_TRAFFIC, L_SOUND, L_AIRPLANE, L_ROTATE, L_SHOT};
    return (unsigned)item < OS_CTRL_COUNT ? T(labels[item]) : "";
}
const char *os_ctrl_item_icon(os_ctrl_item_t item)
{
    static const char *const icons[] = {AETHER_SYM_WIFI_ON, AETHER_SYM_BT_ON, AETHER_SYM_MESH, AETHER_SYM_GPS,
        AETHER_SYM_ADSB, AETHER_SYM_VOLUME, AETHER_SYM_AIRPLANE, AETHER_SYM_ROTATE, AETHER_SYM_SCREENSHOT};
    return (unsigned)item < OS_CTRL_COUNT ? icons[item] : "";
}
bool os_ctrl_item_available(os_ctrl_item_t item)
{
    if (item == OS_CTRL_SCREENSHOT) {
        return os_screenshot_available();
    }
    if (item == OS_CTRL_ROTATE) {
        return rotation_available();
    }
    return (unsigned)item < OS_CTRL_COUNT;
}
bool os_ctrl_block_available(os_ctrl_block_t block)
{
#ifdef OS_CTRL_VOLUME_KEYS
    if (block == OS_CTRL_VOLUME) {
        return !os_volume_supported();
    }
#endif
    return (unsigned)block < OS_CTRL_BLOCK_COUNT;
}

void os_ctrl_build(lv_obj_t *parent)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_set_width(box, LV_PCT(100));
    lv_obj_set_height(box, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(box, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(box, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(box, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(box, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(box, false);

    lv_obj_t *g = make_grid(box);
    lv_obj_add_event_cb(g, grid_deleted, LV_EVENT_DELETE, NULL);

    const os_ctrl_layout_t *layout = os_ctrl_layout();
    s_rotation_visible = rotation_available();
    for (int i = 0; i < OS_CTRL_COUNT; ++i) {
        os_ctrl_item_t id = (os_ctrl_item_t)layout->order[i];
        if (!(layout->visible & (1u << id)) || !os_ctrl_item_available(id)) {
            continue;
        }
        switch (id) {
        case OS_CTRL_WIFI:
            s_t_wifi = make_radio_tile(g, radio_cb, OS_RADIO_WIFI);
            break;
        case OS_CTRL_BT:
            s_t_bt = make_radio_tile(g, radio_cb, OS_RADIO_BT);
            break;
        case OS_CTRL_MESH:
            s_t_mesh = make_radio_tile(g, radio_cb, OS_RADIO_MESH);
            break;
        case OS_CTRL_TRAFFIC:
            s_t_traffic = make_tile(g, traffic_cb);
            break;
        case OS_CTRL_AIRPLANE:
            s_t_air = make_tile(g, airplane_cb);
            break;
        case OS_CTRL_SOUND:
            refresh_ringer(make_tile(g, ringer_cb));
            break;
        case OS_CTRL_GNSS:
            style_tile(make_tile(g, gps_cb), AETHER_SYM_GPS, T(L_GPS), svc_gnss_enabled(), OS_C_BLUE);
            break;
        case OS_CTRL_SCREENSHOT:
            style_tile(make_tile(g, shot_cb), AETHER_SYM_SCREENSHOT, T(L_SHOT), false, 0);
            break;
        case OS_CTRL_ROTATE:
            style_tile(make_tile(g, rotate_cb), AETHER_SYM_ROTATE, T(L_ROTATE), false, 0);
            break;
        default:
            break;
        }
    }
    refresh_radios();
    if (!s_tile_timer) {
        s_tile_timer = lv_timer_create(tile_timer_cb, 1000, NULL);
    }
    size_tiles(g);

    if (layout->blocks & (1u << OS_CTRL_BRIGHTNESS)) {
        make_slider(box, LV_SYMBOL_EYE_OPEN, os_power_brightness(), brightness_cb);
    }
    if ((layout->blocks & (1u << OS_CTRL_VOLUME)) && os_ctrl_block_available(OS_CTRL_VOLUME)) {
        make_slider(box, LV_SYMBOL_VOLUME_MAX, os_audio_volume(), volume_cb);
    }
    if (layout->blocks & (1u << OS_CTRL_MEDIA)) {
        lv_obj_t *media = os_nowplaying_bar(box, false);
        if (media) {
            lv_obj_add_event_cb(media, media_visibility_cb, LV_EVENT_VALUE_CHANGED, NULL);
        }
    }
}

/* --- the pause notice ----------------------------------------------------
 *
 * Pausing is the rule (the app on screen comes first, os_svc.h), and the user
 * is told: one notification while Meshtastic or the air-traffic receiver is paused,
 * naming whoever has the LR2021, taken back when they resume. The Walkie lets
 * go of the radio for an instant at every switch between receive and
 * transmit, so a resume must last two ticks before the notice goes. */
void os_ctrl_chip_tick(void)
{
    static char shown_app[16];
    static char shown_title[48];
    static char shown_holder[16];
    static int calm;

    const char *holder = os_chip_foreground(OS_CHIP_LORA);
    if (!holder && board_lora_lent_to_background()) {
        holder = SVC_AIR_OWNER;
    }

    const bool mesh = os_radio_on(OS_RADIO_MESH) && board_lora_lent();
    const bool air = svc_air_lr_state() == SVC_AIR_BUSY;
    const char *title;
    if (mesh && air) {
        title = T(L_PAUSED_BOTH);
    } else if (mesh) {
        title = T(L_PAUSED_MESH);
    } else if (air) {
        title = T(L_PAUSED_AIR);
    } else {
        title = NULL;
    }
    const char *app = mesh ? "meshtastic" : SVC_AIR_OWNER;

    if (!title || !holder) {
        if (!shown_title[0] || ++calm < 2) {
            return;
        }
        os_notify_drop(shown_app, shown_title);
        shown_app[0] = shown_title[0] = shown_holder[0] = '\0';
        return;
    }
    calm = 0;
    if (!strcmp(shown_title, title) && !strcmp(shown_app, app) && !strcmp(shown_holder, holder)) {
        return;
    }
    if (shown_title[0]) {
        os_notify_drop(shown_app, shown_title);
    }
    const char *name = os_notify_app_name(holder);
    char body[128];
    snprintf(body, sizeof body, T(L_PAUSE_BODY), name && name[0] ? name : holder,
        board_lora_kind() == BOARD_LORA_SX1262 ? "SX1262" : "LR2021");
    os_notify_post(app, OS_NOTE_INFO, title, body);
    snprintf(shown_app, sizeof shown_app, "%s", app);
    snprintf(shown_title, sizeof shown_title, "%s", title);
    snprintf(shown_holder, sizeof shown_holder, "%s", holder);
}
