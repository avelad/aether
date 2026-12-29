#pragma once
#include "aether_font.h"
#include "os_box.h"
#include "os_core.h"
#include "os_label.h"
#include "os_palette.h"
#include "lvgl.h"
#define NF_ACCENT 0x9668ef
#define NF_TINT   0x302346
#define NF_LILAC  0xd0b6ff
static inline lv_obj_t *nf_box(lv_obj_t *p, bool row, bool solid)
{
    lv_obj_t *o = os_box(p);
    lv_obj_set_size(o, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(o, row ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(o, 16, 0);
    lv_obj_set_style_pad_column(o, 16, 0);
    if (solid) {
        lv_obj_set_style_bg_color(o, lv_color_hex(OS_C_CARD), 0);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(o, 20, 0);
        lv_obj_set_style_pad_all(o, 16, 0);
    }
    return o;
}
static inline lv_obj_t *nf_text(lv_obj_t *p, const char *s, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = os_label_wrap(p, s, font, color);
    return l;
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
