/*
 * Settings — iOS-style grouped list. This app owns its own strings (the OS only
 * supplies the language). Changing the language reboots the device to apply it.
 */
#include "app_settings.h"

#include <stdio.h>
#include <string.h>

#include "app_launcher.h"
#include "board.h"
#include "os_core.h"
#include "os_i18n.h"
#include "os_power.h"
#include "os_ui.h"

enum {
    T_NAME, T_DISPLAY, T_BRIGHTNESS, T_SCREEN_OFF, T_ROTATION, T_AUTO,
    T_HOME, T_HOME_BG, T_LANGUAGE, T_INFO, T_COUNT
};
static const char *const STR[OS_LANG_COUNT][T_COUNT] = {
    [OS_LANG_EN] = {"Settings", "Display", "Brightness", "Screen off",
                    "Rotation", "Auto", "Home", "Background", "Language", "Info"},
    [OS_LANG_ES] = {"Ajustes", "Pantalla", "Brillo", "Apagar pantalla",
                    "Rotacion", "Auto", "Inicio", "Fondo", "Idioma", "Info"},
};
static const char *T(int id)
{
    const char *s = STR[os_i18n_lang()][id];
    return s ? s : STR[OS_LANG_EN][id];
}
static const char *settings_name(void) { return T(T_NAME); }

static const int ROT_VALUES[] = {-1, 0, 90, 180, 270};
#define ROT_COUNT ((int)(sizeof(ROT_VALUES) / sizeof(ROT_VALUES[0])))

static const uint32_t HOME_SWATCHES[] = {
    0x0e1116, 0x161b22, 0x14243a, 0x1a1030, 0x0d1f1a, 0x2a1420,
};
#define SWATCH_COUNT ((int)(sizeof(HOME_SWATCHES) / sizeof(HOME_SWATCHES[0])))

static void brightness_cb(lv_event_t *e)
{
    os_power_set_brightness((int)lv_slider_get_value(lv_event_get_target(e)));
}

static void timeout_cb(lv_event_t *e)
{
    uint32_t sel = lv_dropdown_get_selected(lv_event_get_target(e));
    if ((int)sel < OS_POWER_TIMEOUT_COUNT) {
        os_power_set_screen_timeout(OS_POWER_TIMEOUTS[sel]);
    }
}

static void rotation_cb(lv_event_t *e)
{
    uint32_t sel = lv_dropdown_get_selected(lv_event_get_target(e));
    if ((int)sel < ROT_COUNT) os_ui_set_rotation_mode(ROT_VALUES[sel]);
}

static void language_cb(lv_event_t *e)
{
    uint32_t sel = lv_dropdown_get_selected(lv_event_get_target(e));
    if ((os_lang_t)sel != os_i18n_lang()) {
        os_i18n_apply_restart((os_lang_t)sel);  /* reboots */
    }
}

static void swatch_cb(lv_event_t *e)
{
    uint32_t color = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    app_launcher_set_bg(color);
}

/* --- layout helpers (iOS grouped list) --- */

static lv_obj_t *group(lv_obj_t *root, const char *title)
{
    lv_obj_t *hdr = lv_label_create(root);
    lv_label_set_text(hdr, title);
    lv_obj_set_style_text_color(hdr, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_set_style_pad_left(hdr, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_top(hdr, 10, LV_PART_MAIN);

    lv_obj_t *card = lv_obj_create(root);
    lv_obj_set_width(card, LV_PCT(100));
    lv_obj_set_height(card, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_border_width(card, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(card, 14, LV_PART_MAIN);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(card, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(card, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_row(card, 2, LV_PART_MAIN);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    return card;
}

static lv_obj_t *row(lv_obj_t *card, const char *label)
{
    lv_obj_t *r = lv_obj_create(card);
    lv_obj_set_width(r, LV_PCT(100));
    lv_obj_set_height(r, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(r, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(r, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(r, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    if (label != NULL) {
        lv_obj_t *l = lv_label_create(r);
        lv_label_set_text(l, label);
        lv_obj_set_style_text_color(l, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    }
    return r;
}

static void join_labels(char *dst, size_t cap, const char *const *items, int n)
{
    dst[0] = '\0';
    for (int i = 0; i < n; i++) {
        strlcat(dst, items[i], cap);
        if (i + 1 < n) strlcat(dst, "\n", cap);
    }
}

static void on_create(lv_obj_t *root)
{
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 4, LV_PART_MAIN);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);

    /* Display */
    lv_obj_t *disp = group(root, T(T_DISPLAY));

    lv_obj_t *br = row(disp, T(T_BRIGHTNESS));
    lv_obj_t *slider = lv_slider_create(br);
    lv_obj_set_width(slider, 150);
    lv_slider_set_range(slider, 5, 100);
    lv_slider_set_value(slider, os_power_brightness(), LV_ANIM_OFF);
    lv_obj_add_event_cb(slider, brightness_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *to = row(disp, T(T_SCREEN_OFF));
    lv_obj_t *dd = lv_dropdown_create(to);
    lv_obj_set_width(dd, 130);
    char opts[128];
    join_labels(opts, sizeof(opts), OS_POWER_TIMEOUT_LABELS, OS_POWER_TIMEOUT_COUNT);
    lv_dropdown_set_options(dd, opts);
    for (int i = 0; i < OS_POWER_TIMEOUT_COUNT; i++) {
        if (OS_POWER_TIMEOUTS[i] == os_power_screen_timeout()) {
            lv_dropdown_set_selected(dd, i);
            break;
        }
    }
    lv_obj_add_event_cb(dd, timeout_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *ro = row(disp, T(T_ROTATION));
    lv_obj_t *rot = lv_dropdown_create(ro);
    lv_obj_set_width(rot, 130);
    char ropts[48];
    snprintf(ropts, sizeof(ropts), "%s\n0\n90\n180\n270", T(T_AUTO));
    lv_dropdown_set_options(rot, ropts);
    for (int i = 0; i < ROT_COUNT; i++) {
        if (ROT_VALUES[i] == os_ui_rotation_mode()) {
            lv_dropdown_set_selected(rot, i);
            break;
        }
    }
    lv_obj_add_event_cb(rot, rotation_cb, LV_EVENT_VALUE_CHANGED, NULL);

    /* Home — background colour swatches */
    lv_obj_t *home = group(root, T(T_HOME));
    lv_obj_t *bgrow = row(home, T(T_HOME_BG));
    lv_obj_t *sw = lv_obj_create(bgrow);
    lv_obj_set_size(sw, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(sw, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(sw, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(sw, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(sw, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(sw, LV_FLEX_FLOW_ROW);
    lv_obj_remove_flag(sw, LV_OBJ_FLAG_SCROLLABLE);
    uint32_t cur_bg = app_launcher_bg();
    for (int i = 0; i < SWATCH_COUNT; i++) {
        lv_obj_t *dot = lv_obj_create(sw);
        lv_obj_set_size(dot, 28, 28);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_bg_color(dot, lv_color_hex(HOME_SWATCHES[i]), LV_PART_MAIN);
        lv_obj_set_style_border_color(dot, lv_color_hex(0x58a6ff), LV_PART_MAIN);
        lv_obj_set_style_border_width(dot, HOME_SWATCHES[i] == cur_bg ? 2 : 0,
                                      LV_PART_MAIN);
        lv_obj_add_event_cb(dot, swatch_cb, LV_EVENT_CLICKED,
                            (void *)(uintptr_t)HOME_SWATCHES[i]);
    }

    /* Language (change reboots) */
    lv_obj_t *lang_g = group(root, T(T_LANGUAGE));
    lv_obj_t *lr = row(lang_g, T(T_LANGUAGE));
    lv_obj_t *lang = lv_dropdown_create(lr);
    lv_obj_set_width(lang, 150);
    char lopts[128];
    join_labels(lopts, sizeof(lopts), OS_LANG_LABELS, OS_LANG_COUNT);
    lv_dropdown_set_options(lang, lopts);
    lv_dropdown_set_selected(lang, (uint32_t)os_i18n_lang());
    lv_obj_add_event_cb(lang, language_cb, LV_EVENT_VALUE_CHANGED, NULL);

    /* Info */
    const board_info_t *bi = board_info();
    lv_obj_t *info = group(root, T(T_INFO));
    char line[64];
    snprintf(line, sizeof(line), "%dx%d", bi->screen_w, bi->screen_h);
    lv_obj_t *r1 = row(info, bi->model);
    lv_obj_t *v1 = lv_label_create(r1);
    lv_label_set_text(v1, line);
    lv_obj_set_style_text_color(v1, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_t *r2 = row(info, "microSD");
    lv_obj_t *v2 = lv_label_create(r2);
    lv_label_set_text(v2, bi->sd_mounted ? "mounted" : "-");
    lv_obj_set_style_text_color(v2, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_t *r3 = row(info, "Aether");
    lv_obj_t *v3 = lv_label_create(r3);
    lv_label_set_text(v3, "Phase 1");
    lv_obj_set_style_text_color(v3, lv_color_hex(0x7d8590), LV_PART_MAIN);
}

static const os_app_t SETTINGS_APP = {
    .id = "settings",
    .name = settings_name,
    .icon = LV_SYMBOL_SETTINGS,
    .color = 0x8a949e,
    .on_create = on_create,
    .on_destroy = NULL,
};

void app_settings_register(void) { os_app_register(&SETTINGS_APP); }
