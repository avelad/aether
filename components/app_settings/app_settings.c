/*
 * Settings app. Phase 1 covers Display (brightness, screen-off timeout) and
 * device Info. Notifications, language, service background toggles, rotation and
 * factory reset are added as those subsystems land (ARCHITECTURE §7.1).
 */
#include "app_settings.h"

#include <stdio.h>
#include <string.h>

#include "board.h"
#include "os_core.h"
#include "os_power.h"

static void brightness_cb(lv_event_t *e)
{
    lv_obj_t *slider = lv_event_get_target(e);
    os_power_set_brightness((int)lv_slider_get_value(slider));
}

static void timeout_cb(lv_event_t *e)
{
    lv_obj_t *dd = lv_event_get_target(e);
    uint32_t sel = lv_dropdown_get_selected(dd);
    if ((int)sel < OS_POWER_TIMEOUT_COUNT) {
        os_power_set_screen_timeout(OS_POWER_TIMEOUTS[sel]);
    }
}

static lv_obj_t *section(lv_obj_t *root, const char *title)
{
    lv_obj_t *lbl = lv_label_create(root);
    lv_label_set_text(lbl, title);
    lv_obj_set_style_text_color(lbl, lv_color_hex(0x7d8590), LV_PART_MAIN);
    lv_obj_set_style_pad_top(lbl, 8, LV_PART_MAIN);

    lv_obj_t *card = lv_obj_create(root);
    lv_obj_set_width(card, LV_PCT(100));
    lv_obj_set_height(card, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_border_width(card, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(card, 12, LV_PART_MAIN);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(card, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_row(card, 10, LV_PART_MAIN);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    return card;
}

static void row_label(lv_obj_t *card, const char *text)
{
    lv_obj_t *l = lv_label_create(card);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, lv_color_hex(0xc9d1d9), LV_PART_MAIN);
}

static void on_create(lv_obj_t *root)
{
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 6, LV_PART_MAIN);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);

    /* --- Display --- */
    lv_obj_t *disp = section(root, "DISPLAY");

    row_label(disp, "Brightness");
    lv_obj_t *slider = lv_slider_create(disp);
    lv_obj_set_width(slider, LV_PCT(100));
    lv_slider_set_range(slider, 5, 100);
    lv_slider_set_value(slider, os_power_brightness(), LV_ANIM_OFF);
    lv_obj_add_event_cb(slider, brightness_cb, LV_EVENT_VALUE_CHANGED, NULL);

    row_label(disp, "Turn screen off after");
    lv_obj_t *dd = lv_dropdown_create(disp);
    lv_obj_set_width(dd, LV_PCT(100));
    char opts[128];
    opts[0] = '\0';
    for (int i = 0; i < OS_POWER_TIMEOUT_COUNT; i++) {
        strlcat(opts, OS_POWER_TIMEOUT_LABELS[i], sizeof(opts));
        if (i + 1 < OS_POWER_TIMEOUT_COUNT) strlcat(opts, "\n", sizeof(opts));
    }
    lv_dropdown_set_options(dd, opts);
    for (int i = 0; i < OS_POWER_TIMEOUT_COUNT; i++) {
        if (OS_POWER_TIMEOUTS[i] == os_power_screen_timeout()) {
            lv_dropdown_set_selected(dd, i);
            break;
        }
    }
    lv_obj_add_event_cb(dd, timeout_cb, LV_EVENT_VALUE_CHANGED, NULL);

    /* --- Info --- */
    const board_info_t *bi = board_info();
    lv_obj_t *info = section(root, "INFO");
    char line[96];
    snprintf(line, sizeof(line), "Model: %s", bi->model);
    row_label(info, line);
    snprintf(line, sizeof(line), "Screen: %dx%d", bi->screen_w, bi->screen_h);
    row_label(info, line);
    snprintf(line, sizeof(line), "microSD: %s", bi->sd_mounted ? "mounted" : "not present");
    row_label(info, line);
    int bat = board_battery_percent();
    if (bat >= 0) snprintf(line, sizeof(line), "Battery: %d%%", bat);
    else          snprintf(line, sizeof(line), "Battery: n/a");
    row_label(info, line);
    row_label(info, "Firmware: Aether (Phase 1)");

    /* --- Coming soon --- */
    lv_obj_t *soon = section(root, "MORE (coming)");
    row_label(soon, "Notifications, Language, Rotation,");
    row_label(soon, "service background toggles, factory reset");
}

static const os_app_t SETTINGS_APP = {
    .id = "settings",
    .name = "Settings",
    .on_create = on_create,
    .on_destroy = NULL,
};

void app_settings_register(void) { os_app_register(&SETTINGS_APP); }
