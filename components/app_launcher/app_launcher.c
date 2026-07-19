#include "app_launcher.h"

#include <string.h>

#include "os_core.h"
#include "os_i18n.h"

static void tile_event_cb(lv_event_t *e)
{
    const char *id = (const char *)lv_event_get_user_data(e);
    os_app_open(id);
}

static void on_create(lv_obj_t *root)
{
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(root, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(root, 20, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 20, LV_PART_MAIN);
    lv_obj_set_style_pad_column(root, 20, LV_PART_MAIN);

    for (int i = 0; i < os_app_count(); i++) {
        const os_app_t *a = os_app_at(i);
        if (strcmp(a->id, "launcher") == 0) continue;

        lv_obj_t *tile = lv_button_create(root);
        lv_obj_set_size(tile, 150, 110);
        lv_obj_set_style_bg_color(tile, lv_color_hex(0x21262d), LV_PART_MAIN);
        lv_obj_set_style_radius(tile, 16, LV_PART_MAIN);
        lv_obj_add_event_cb(tile, tile_event_cb, LV_EVENT_CLICKED, (void *)a->id);

        lv_obj_t *label = lv_label_create(tile);
        lv_label_set_text(label, os_tr(a->name));
        lv_obj_center(label);
    }
}

static const os_app_t LAUNCHER_APP = {
    .id = "launcher",
    .name = "app.launcher",
    .on_create = on_create,
    .on_destroy = NULL,
};

void app_launcher_register(void) { os_app_register(&LAUNCHER_APP); }
