#include "os_slider.h"

#include "os_box.h"
#include "os_metrics.h"
#include "os_palette.h"

#define TRACK 16
#define KNOB  12 /* what the knob stands out of the track, all round */

lv_obj_t *os_slider(lv_obj_t *parent, int32_t min, int32_t max, int32_t value, uint32_t accent,
    lv_event_cb_t changed, void *user_data)
{
    lv_obj_t *s = lv_slider_create(parent);
    os_fill_width(s);
    lv_obj_set_height(s, TRACK);
    /* A finger lands above or below a track this thin. */
    lv_obj_set_ext_click_area(s, (OS_TOUCH_FLOOR - TRACK) / 2);
    lv_obj_set_style_margin_hor(s, TRACK / 2 + KNOB, LV_PART_MAIN);
    lv_obj_set_style_margin_ver(s, KNOB, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s, lv_color_hex(OS_C_OFF), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s, lv_color_hex(accent), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s, lv_color_hex(OS_C_WHITE), LV_PART_KNOB);
    lv_obj_set_style_pad_all(s, KNOB, LV_PART_KNOB);
    lv_slider_set_range(s, min, max);
    lv_slider_set_value(s, value, LV_ANIM_OFF);
    if (changed) {
        lv_obj_add_event_cb(s, changed, LV_EVENT_VALUE_CHANGED, user_data);
    }
    return s;
}
