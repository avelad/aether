#pragma once

#include "aether_font.h"
#include "lvgl.h"
#include "os_box.h"
#include "os_core.h"
#include "os_label.h"
#include "os_palette.h"

/* Shared geometry and colours for the three sections and their detail views. */
#define SG_ACCENT 0x9668ef
#define SG_TINT   0x302346
#define SG_LILAC  0xd0b6ff

enum {
    SG_REMOTES,
    SG_CAPTURE,
    SG_FILES
};

static inline lv_obj_t *sg_box(lv_obj_t *parent, lv_flex_flow_t flow, bool solid)
{
    lv_obj_t *o = os_flex(parent, flow, 16);
    if (solid) {
        os_card_ground(o);
        lv_obj_set_style_pad_all(o, 24, 0);
    }
    return o;
}

static inline lv_obj_t *sg_label(lv_obj_t *p, const char *s, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = os_label(p, s, font, color);
    return l;
}

static inline lv_obj_t *sg_prose(lv_obj_t *p, const char *s, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = sg_label(p, s, font, color);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    return l;
}

static inline void sg_grow(lv_obj_t *o)
{
    lv_obj_set_width(o, 0);
    lv_obj_set_flex_grow(o, 1);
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
    lv_obj_set_style_pad_all(root, 32, 0);
    lv_obj_set_style_pad_row(root, 16, 0);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(root, false);
}

static inline void sg_heading(lv_obj_t *p, const char *title, const char *meta)
{
    lv_obj_t *h = sg_box(p, LV_FLEX_FLOW_COLUMN, false);
    lv_obj_set_style_pad_row(h, 4, 0);
    sg_prose(h, title, &aether_font_32, OS_C_TEXT);
    if (meta) {
        sg_prose(h, meta, &aether_font_20, OS_C_DIM);
    }
}
