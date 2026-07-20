/*
 * Home / launcher — a springboard concept (iOS/Android style): a clock + date at
 * the top and a grid of app icon tiles below, over a user-customizable background
 * colour (stored in NVS, set from Settings). Tapping a tile opens the app.
 */
#include "app_launcher.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "nvs.h"
#include "os_core.h"

#define HOME_BG_DEFAULT 0x0e1116

static lv_obj_t   *s_clock;
static lv_obj_t   *s_date;
static lv_timer_t *s_timer;

uint32_t app_launcher_bg(void)
{
    uint32_t color = HOME_BG_DEFAULT;
    nvs_handle_t h;
    if (nvs_open("launcher", NVS_READONLY, &h) == ESP_OK) {
        int32_t v;
        if (nvs_get_i32(h, "bg", &v) == ESP_OK) color = (uint32_t)v;
        nvs_close(h);
    }
    return color;
}

void app_launcher_set_bg(uint32_t color)
{
    nvs_handle_t h;
    if (nvs_open("launcher", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "bg", (int32_t)color);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void tick_cb(lv_timer_t *t)
{
    (void)t;
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char buf[24];
    strftime(buf, sizeof(buf), "%H:%M", &tm);
    lv_label_set_text(s_clock, buf);
    strftime(buf, sizeof(buf), "%a %d %b", &tm);
    lv_label_set_text(s_date, buf);
}

static void tile_cb(lv_event_t *e)
{
    os_app_open((const char *)lv_event_get_user_data(e));
}

static void on_create(lv_obj_t *root)
{
    lv_obj_set_style_bg_color(root, lv_color_hex(app_launcher_bg()), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(root, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_top(root, 44, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 6, LV_PART_MAIN);

    s_clock = lv_label_create(root);
    lv_obj_set_style_text_color(s_clock, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_clock, &lv_font_montserrat_48, LV_PART_MAIN);
    lv_label_set_text(s_clock, "--:--");

    s_date = lv_label_create(root);
    lv_obj_set_style_text_color(s_date, lv_color_hex(0x9aa4b2), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_date, &lv_font_montserrat_20, LV_PART_MAIN);
    lv_label_set_text(s_date, "");

    lv_obj_t *grid = lv_obj_create(root);
    lv_obj_set_width(grid, LV_PCT(100));
    lv_obj_set_flex_grow(grid, 1);
    lv_obj_set_style_bg_opa(grid, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(grid, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_top(grid, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_row(grid, 20, LV_PART_MAIN);
    lv_obj_set_style_pad_column(grid, 22, LV_PART_MAIN);

    for (int i = 0; i < os_app_count(); i++) {
        const os_app_t *a = os_app_at(i);
        if (strcmp(a->id, "launcher") == 0) continue;

        lv_obj_t *cell = lv_obj_create(grid);
        lv_obj_set_size(cell, 96, 110);
        lv_obj_set_style_bg_opa(cell, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(cell, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(cell, 0, LV_PART_MAIN);
        lv_obj_set_flex_flow(cell, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(cell, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(cell, 7, LV_PART_MAIN);
        lv_obj_remove_flag(cell, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(cell, tile_cb, LV_EVENT_CLICKED, (void *)a->id);

        lv_obj_t *icon = lv_obj_create(cell);
        lv_obj_set_size(icon, 66, 66);
        lv_obj_set_style_radius(icon, 18, LV_PART_MAIN);
        lv_obj_set_style_bg_color(icon, lv_color_hex(a->color ? a->color : 0x30363d),
                                  LV_PART_MAIN);
        lv_obj_set_style_border_width(icon, 0, LV_PART_MAIN);
        lv_obj_remove_flag(icon, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(icon, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *sym = lv_label_create(icon);
        lv_label_set_text(sym, a->icon ? a->icon : LV_SYMBOL_DUMMY);
        lv_obj_set_style_text_font(sym, &lv_font_montserrat_28, LV_PART_MAIN);
        lv_obj_set_style_text_color(sym, lv_color_hex(0xffffff), LV_PART_MAIN);
        lv_obj_center(sym);

        lv_obj_t *label = lv_label_create(cell);
        lv_label_set_text(label, a->name());
        lv_obj_set_style_text_color(label, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    }

    s_timer = lv_timer_create(tick_cb, 1000, NULL);
    tick_cb(NULL);
}

static void on_destroy(void)
{
    if (s_timer != NULL) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
    s_clock = s_date = NULL;
}

static const char *launcher_name(void) { return "Aether"; }

static const os_app_t LAUNCHER_APP = {
    .id = "launcher",
    .name = launcher_name,
    .icon = LV_SYMBOL_HOME,
    .on_create = on_create,
    .on_destroy = on_destroy,
};

void app_launcher_register(void) { os_app_register(&LAUNCHER_APP); }
