#pragma once

#include "aether_font.h"
#include "lvgl.h"
#include "os_core.h"

/* Shared geometry and colours for the three sections and their detail views. */
#define SG_BG     0x0b0e14
#define SG_CARD   0x151b26
#define SG_INSET  0x101620
#define SG_EDGE   0x293245
#define SG_TEXT   0xf2f4fa
#define SG_MUTED  0x9ba7bc
#define SG_ACCENT 0x9668ef
#define SG_TINT   0x302346
#define SG_LILAC  0xd0b6ff
#define SG_GREEN  0x62d7ac

enum { SG_REMOTES, SG_CAPTURE, SG_FILES };

static inline bool sg_wide(void)
{
    return lv_display_get_horizontal_resolution(NULL) >
           lv_display_get_vertical_resolution(NULL);
}

static inline lv_obj_t *sg_box(lv_obj_t *parent, lv_flex_flow_t flow, bool solid)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(o, flow);
    lv_obj_set_style_pad_row(o, 16, 0);
    lv_obj_set_style_pad_column(o, 16, 0);
    if (solid) {
        lv_obj_set_style_bg_color(o, lv_color_hex(SG_CARD), 0);
        lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(o, 20, 0);
        lv_obj_set_style_pad_all(o, 16, 0);
    }
    lv_obj_set_scrollable(o, false);
    lv_obj_set_clickable(o, false);
    return o;
}

static inline lv_obj_t *sg_label(lv_obj_t *p, const char *s,
                                 const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = lv_label_create(p);
    lv_label_set_text(l, s);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    return l;
}

static inline lv_obj_t *sg_prose(lv_obj_t *p, const char *s,
                                 const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = sg_label(p, s, font, color);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    return l;
}

static inline lv_obj_t *sg_button(lv_obj_t *p, const char *s, int height,
                                  uint32_t color, lv_event_cb_t cb, uintptr_t data)
{
    lv_obj_t *b = lv_button_create(p);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, LV_SIZE_CONTENT, height);
    lv_obj_set_style_pad_hor(b, 16, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_80, LV_STATE_PRESSED);
    lv_obj_set_style_opa(b, LV_OPA_40, LV_STATE_DISABLED);
    lv_obj_set_style_radius(b, 16, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(SG_EDGE), 0);
    lv_obj_set_style_border_width(b, color == SG_CARD || color == SG_INSET ? 1 : 0, 0);
    if (height == OS_CHIP_H) lv_obj_set_ext_click_area(b, OS_CHIP_EXT);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)data);
    lv_obj_t *l = sg_label(b, s, &aether_font_26, SG_TEXT);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(l);
    return b;
}

static inline void sg_grow(lv_obj_t *o)
{
    lv_obj_set_width(o, 0);
    lv_obj_set_flex_grow(o, 1);
}

static inline lv_obj_t *sg_full(lv_obj_t *p, const char *s, uint32_t color,
                                lv_event_cb_t cb, uintptr_t data)
{
    lv_obj_t *b = sg_button(p, s, OS_ROW_MIN, color, cb, data);
    lv_obj_set_width(b, LV_PCT(100));
    lv_obj_t *l = lv_obj_get_child(b, 0);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    return b;
}

static inline lv_obj_t *sg_row(lv_obj_t *p, int height)
{
    lv_obj_t *r = sg_box(p, LV_FLEX_FLOW_ROW, false);
    lv_obj_set_height(r, height);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return r;
}

static inline lv_obj_t *sg_scroll(lv_obj_t *p)
{
    lv_obj_t *o = sg_box(p, LV_FLEX_FLOW_COLUMN, false);
    lv_obj_set_height(o, 0);
    lv_obj_set_flex_grow(o, 1);
    lv_obj_set_scrollable(o, true);
    lv_obj_set_scroll_dir(o, LV_DIR_VER);
    return o;
}

static inline void sg_root_style(lv_obj_t *root)
{
    lv_obj_set_style_bg_color(root, lv_color_hex(SG_BG), 0);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(root, 32, 0);
    lv_obj_set_style_pad_row(root, 16, 0);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(root, false);
}

static inline void sg_heading(lv_obj_t *p, const char *title, const char *meta)
{
    lv_obj_t *h = sg_box(p, LV_FLEX_FLOW_COLUMN, false);
    lv_obj_set_style_pad_row(h, 4, 0);
    sg_prose(h, title, &aether_font_32, SG_TEXT);
    if (meta) sg_prose(h, meta, &aether_font_20, SG_MUTED);
}
