#include "os_label.h"

void os_label_scroll(lv_obj_t *label)
{
    static lv_style_t scroll_style;
    static bool scroll_ready;
    if (!scroll_ready) {
        static lv_anim_t tmpl;
        lv_anim_init(&tmpl);
        lv_anim_set_delay(&tmpl, 1000);
        lv_anim_set_repeat_delay(&tmpl, 3000);
        lv_anim_set_repeat_count(&tmpl, LV_ANIM_REPEAT_INFINITE);
        lv_style_init(&scroll_style);
        lv_style_set_anim(&scroll_style, &tmpl);
        scroll_ready = true;
    }
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
    lv_obj_add_style(label, &scroll_style, LV_STATE_DEFAULT);
}

void os_label_cut(lv_obj_t *label)
{
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
}
