#pragma once
#include "aether_font.h"
#include "os_core.h"
#include "lvgl.h"
#define NF_BG     0x0b0e14
#define NF_CARD   0x151b26
#define NF_INSET  0x101620
#define NF_EDGE   0x293245
#define NF_TEXT   0xf2f4fa
#define NF_MUTED  0x9ba7bc
#define NF_ACCENT 0x9668ef
#define NF_TINT   0x302346
#define NF_LILAC  0xd0b6ff
#define NF_GREEN  0x62d7ac
#define NF_WARN   0xf0b429
#define NF_RED    0xff7b72
static inline lv_obj_t *nf_box(lv_obj_t *p, bool row, bool solid)
{
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(o, row ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(o, 16, 0);
    lv_obj_set_style_pad_column(o, 16, 0);
    lv_obj_set_clickable(o, false);
    lv_obj_set_scrollable(o, false);
    if (solid) {
        lv_obj_set_style_bg_color(o, lv_color_hex(NF_CARD), 0);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(o, 20, 0);
        lv_obj_set_style_pad_all(o, 16, 0);
    }
    return o;
}
static inline lv_obj_t *nf_text(lv_obj_t *p, const char *s, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = lv_label_create(p);
    lv_label_set_text(l, s);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    return l;
}
static inline lv_obj_t *nf_button(lv_obj_t *p, const char *s, lv_event_cb_t cb, uint32_t color, void *data)
{
    lv_obj_t *b = lv_button_create(p);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_radius(b, 16, 0);
    lv_obj_set_style_pad_hor(b, 16, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_80, LV_STATE_PRESSED);
    lv_obj_set_style_border_width(b, color == NF_INSET ? 1 : 0, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(NF_EDGE), 0);
    lv_obj_t *l = nf_text(b, s, &aether_font_26, NF_TEXT);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(l);
    if (cb) {
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, data);
    }
    return b;
}
static inline void nf_grow(lv_obj_t *o)
{
    lv_obj_set_width(o, 0);
    lv_obj_set_flex_grow(o, 1);
}
static inline lv_obj_t *nf_scroll(lv_obj_t *p)
{
    lv_obj_t *o = nf_box(p, false, false);
    lv_obj_set_height(o, 0);
    lv_obj_set_flex_grow(o, 1);
    lv_obj_set_clickable(o, true);
    lv_obj_set_scrollable(o, true);
    lv_obj_set_scroll_dir(o, LV_DIR_VER);
    return o;
}
