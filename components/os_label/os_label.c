#include "os_label.h"

lv_obj_t *os_label(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), LV_PART_MAIN);
    return l;
}

lv_obj_t *os_label_wrap(lv_obj_t *parent, const char *text, const lv_font_t *font, uint32_t colour)
{
    /* A label wraps by itself once something limits its width. */
    lv_obj_t *l = os_label(parent, text, font, colour);
    lv_obj_set_width(l, LV_PCT(100));
    return l;
}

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
