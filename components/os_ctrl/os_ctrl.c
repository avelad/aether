#include "os_ctrl.h"

#include <stdint.h>

#include "nvs.h"
#include "os_audio.h"
#include "os_i18n.h"
#include "os_notify.h"
#include "os_power.h"
#include "os_screenshot.h"
#include "os_ui.h"
#include "aether_icons.h"
#include "aether_font.h"
#include "os_svc.h"
#include "svc_gnss.h"

enum { L_ROTLOCK, L_RID, L_MESH, L_SOUND, L_VIBRATE, L_SILENT, L_GPS,
       L_SHOT, L_WIFI, L_BT, L_AIRPLANE, L_COUNT };
static const char *const STR[OS_LANG_COUNT][L_COUNT] = {
    [OS_LANG_EN] = {"Rotate lock", "Remote ID", "Meshtastic", "Sound", "Vibrate", "Silent", "GPS", "Screenshot", "Wi-Fi", "Bluetooth", "Airplane"},
    [OS_LANG_ES] = {"Bloq. giro", "Remote ID", "Meshtastic", "Sonido", "Vibración", "Silencio", "GPS", "Captura", "Wi-Fi", "Bluetooth", "Modo avión"},
    [OS_LANG_FR] = {"Verr. rotation", "Remote ID", "Meshtastic", "Son", "Vibreur", "Silencieux", "GPS", "Capture", "Wi-Fi", "Bluetooth", "Mode avion"},
    [OS_LANG_DE] = {"Drehsperre", "Remote ID", "Meshtastic", "Ton", "Vibration", "Lautlos", "GPS", "Screenshot", "WLAN", "Bluetooth", "Flugmodus"},
    [OS_LANG_IT] = {"Blocco rot.", "Remote ID", "Meshtastic", "Suono", "Vibrazione", "Silenzioso", "GPS", "Schermata", "Wi-Fi", "Bluetooth", "Modalità aereo"},
    [OS_LANG_PT] = {"Bloq. rotação", "Remote ID", "Meshtastic", "Som", "Vibração", "Silêncio", "GPS", "Captura", "Wi-Fi", "Bluetooth", "Modo avião"},
};
static const char *T(int id)
{
    const char *s = STR[os_i18n_lang()][id];
    return s ? s : STR[OS_LANG_EN][id];
}


/* --- tiles --- */

static void style_tile(lv_obj_t *tile, const char *icon, const char *text,
                       bool on, uint32_t color)
{
    lv_obj_set_style_bg_color(tile, lv_color_hex(on ? color : 0x21262d), LV_PART_MAIN);
    lv_color_t fg = lv_color_hex(on ? 0xffffff : 0x8b98a5);
    lv_obj_t *ic = lv_obj_get_child(tile, 0);
    lv_obj_t *tx = lv_obj_get_child(tile, 1);
    lv_label_set_text(ic, icon);
    lv_obj_set_style_text_color(ic, fg, LV_PART_MAIN);
    lv_label_set_text(tx, text);
    lv_obj_set_style_text_color(tx, fg, LV_PART_MAIN);
}

static void refresh_ringer(lv_obj_t *tile)
{
    switch (os_audio_ringer()) {
        case OS_RINGER_VIBRATE:
            style_tile(tile, LV_SYMBOL_BELL, T(L_VIBRATE), true, 0xb8860b); break;
        case OS_RINGER_SILENT:
            style_tile(tile, LV_SYMBOL_MUTE, T(L_SILENT), true, 0x484f58); break;
        default:
            style_tile(tile, LV_SYMBOL_VOLUME_MAX, T(L_SOUND), true, 0x1f6feb); break;
    }
}

static void ringer_cb(lv_event_t *e)
{
    os_audio_cycle_ringer();
    refresh_ringer(lv_event_get_target(e));
}
static void rotlock_cb(lv_event_t *e)
{
    os_ui_toggle_rotation_lock();
    style_tile(lv_event_get_target(e), LV_SYMBOL_REFRESH, T(L_ROTLOCK),
               os_ui_rotation_locked(), 0x1f6feb);
}
/* Every radio tile, restyled from the truth.
 *
 * A callback that restyles only the tile it was on was fine while the toggles
 * were independent. They are not: the C6 runs one mode, so switching Wi-Fi on
 * puts Remote ID out, and airplane mode puts all four out. The tile you did not
 * touch has to change too, or the grid shows a state the device is not in. */
static lv_obj_t *s_t_rid, *s_t_wifi, *s_t_bt, *s_t_mesh, *s_t_air;

static void refresh_radios(void)
{
    if (s_t_rid)  style_tile(s_t_rid,  AETHER_SYM_REMOTEID, T(L_RID),
                             os_radio_on(OS_RADIO_RID), 0x2f9e44);
    if (s_t_wifi) style_tile(s_t_wifi, AETHER_SYM_WIFI_ON, T(L_WIFI),
                             os_radio_on(OS_RADIO_WIFI), 0x1f6feb);
    if (s_t_bt)   style_tile(s_t_bt,   AETHER_SYM_BT_ON, T(L_BT),
                             os_radio_on(OS_RADIO_BT), 0x4c8dff);
    if (s_t_mesh) style_tile(s_t_mesh, AETHER_SYM_MESH, T(L_MESH),
                             os_radio_on(OS_RADIO_MESH), 0x7048e8);
    if (s_t_air)  style_tile(s_t_air,  AETHER_SYM_AIRPLANE, T(L_AIRPLANE),
                             os_airplane(), 0xe3902b);
}

static void gps_cb(lv_event_t *e)
{
    bool on = !svc_gnss_enabled();
    svc_gnss_set_enabled(on);
    style_tile(lv_event_get_target(e), LV_SYMBOL_GPS, T(L_GPS), on, 0x1f6feb);
}

static lv_obj_t *make_row(lv_obj_t *box)
{
    lv_obj_t *r = lv_obj_create(box);
    lv_obj_set_width(r, LV_PCT(100));
    lv_obj_set_height(r, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(r, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(r, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(r, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    return r;
}

static lv_obj_t *make_tile(lv_obj_t *row, lv_event_cb_t cb)
{
    lv_obj_t *t = lv_button_create(row);
    lv_obj_set_height(t, 64);
    lv_obj_set_flex_grow(t, 1);
    lv_obj_set_style_radius(t, 14, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(t, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(t, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(t, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(t, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(t, 9, LV_PART_MAIN);
    lv_obj_set_style_pad_row(t, 6, LV_PART_MAIN);
    if (cb) lv_obj_add_event_cb(t, cb, LV_EVENT_CLICKED, NULL);
    lv_label_create(t);  /* child 0: icon */
    lv_label_create(t);  /* child 1: text */
    return t;
}

/* A tile whose icon comes from the Aether set rather than LVGL's built-ins.
 * The shade lives on lv_layer_top(), which does not inherit the theme font, so
 * the glyph has to be named here or it draws a box. */
static lv_obj_t *make_radio_tile(lv_obj_t *row, lv_event_cb_t cb, os_radio_t r)
{
    lv_obj_t *t = make_tile(row, NULL);
    lv_obj_add_event_cb(t, cb, LV_EVENT_CLICKED, (void *)(uintptr_t)r);
    lv_obj_set_style_text_font(lv_obj_get_child(t, 0), &aether_icons_20,
                               LV_PART_MAIN);
    return t;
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
    lv_obj_set_style_bg_color(r, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_border_width(r, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(r, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_all(r, 11, LV_PART_MAIN);
    lv_obj_set_style_pad_column(r, 10, LV_PART_MAIN);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *ic = lv_label_create(r);
    lv_label_set_text(ic, icon);
    lv_obj_set_style_text_color(ic, lv_color_hex(0xe6edf3), LV_PART_MAIN);

    lv_obj_t *sl = lv_slider_create(r);
    lv_obj_set_flex_grow(sl, 1);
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
    lv_obj_remove_flag(box, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *r1 = make_row(box);
    refresh_ringer(make_tile(r1, ringer_cb));
    lv_obj_t *rl = make_tile(r1, rotlock_cb);
    style_tile(rl, LV_SYMBOL_REFRESH, T(L_ROTLOCK), os_ui_rotation_locked(), 0x1f6feb);

    /* Airplane first: it is the one that governs the four below it. */
    lv_obj_t *r2 = make_row(box);
    s_t_air  = make_radio_tile(r2, airplane_cb, 0);
    s_t_rid  = make_radio_tile(r2, radio_cb, OS_RADIO_RID);

    lv_obj_t *r2b = make_row(box);
    s_t_wifi = make_radio_tile(r2b, radio_cb, OS_RADIO_WIFI);
    s_t_bt   = make_radio_tile(r2b, radio_cb, OS_RADIO_BT);

    lv_obj_t *r2c = make_row(box);
    s_t_mesh = make_radio_tile(r2c, radio_cb, OS_RADIO_MESH);
    lv_obj_t *pad2 = lv_obj_create(r2c);
    lv_obj_set_height(pad2, 64);
    lv_obj_set_flex_grow(pad2, 1);
    lv_obj_set_style_bg_opa(pad2, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(pad2, 0, LV_PART_MAIN);
    lv_obj_remove_flag(pad2, LV_OBJ_FLAG_CLICKABLE);

    refresh_radios();

    lv_obj_t *r3 = make_row(box);
    lv_obj_t *gps = make_tile(r3, gps_cb);
    style_tile(gps, LV_SYMBOL_GPS, T(L_GPS), svc_gnss_enabled(), 0x1f6feb);
    /* Screenshot only appears when there is a card to write it to -- an
     * always-visible button that cannot work is worse than no button. */
    if (os_screenshot_available()) {
        lv_obj_t *shot = make_tile(r3, shot_cb);
        style_tile(shot, LV_SYMBOL_IMAGE, T(L_SHOT), false, 0xd29922);
    } else {
        /* Empty half so the GPS tile keeps the grid's column width. */
        lv_obj_t *pad = lv_obj_create(r3);
        lv_obj_set_height(pad, 64);
        lv_obj_set_flex_grow(pad, 1);
        lv_obj_set_style_bg_opa(pad, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(pad, 0, LV_PART_MAIN);
        lv_obj_remove_flag(pad, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    }

    make_slider(box, LV_SYMBOL_EYE_OPEN, os_power_brightness(), brightness_cb);
    make_slider(box, LV_SYMBOL_VOLUME_MAX, os_audio_volume(), volume_cb);
}
