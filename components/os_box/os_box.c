#include "os_box.h"

#include "aether_font.h"
#include "os_label.h"
#include "os_metrics.h"
#include "os_palette.h"

#define CARD_RADIUS 16
#define CARD_PAD    24
#define CARD_GAP    8

lv_obj_t *os_box(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_clickable(o, false);
    lv_obj_set_scrollable(o, false);
    return o;
}

lv_obj_t *os_box_fill(lv_obj_t *parent, uint32_t colour, int32_t radius)
{
    lv_obj_t *o = os_box(parent);
    lv_obj_set_style_bg_color(o, lv_color_hex(colour), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(o, radius, LV_PART_MAIN);
    return o;
}

static void lay(lv_obj_t *o, lv_flex_flow_t flow, int32_t gap)
{
    lv_obj_set_size(o, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(o, flow);
    lv_obj_set_style_pad_row(o, gap, LV_PART_MAIN);
    lv_obj_set_style_pad_column(o, gap, LV_PART_MAIN);
}

lv_obj_t *os_flex(lv_obj_t *parent, lv_flex_flow_t flow, int32_t gap)
{
    lv_obj_t *o = os_box(parent);
    lay(o, flow, gap);
    return o;
}

lv_obj_t *os_column(lv_obj_t *parent, int32_t gap)
{
    return os_flex(parent, LV_FLEX_FLOW_COLUMN, gap);
}

lv_obj_t *os_row(lv_obj_t *parent, int32_t gap)
{
    lv_obj_t *o = os_flex(parent, LV_FLEX_FLOW_ROW, gap);
    lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return o;
}

lv_obj_t *os_card(lv_obj_t *parent)
{
    lv_obj_t *o = os_box_fill(parent, OS_C_CARD, CARD_RADIUS);
    lay(o, LV_FLEX_FLOW_COLUMN, CARD_GAP);
    lv_obj_set_style_pad_all(o, CARD_PAD, LV_PART_MAIN);
    return o;
}

lv_obj_t *os_scroller(lv_obj_t *parent, int32_t gap)
{
    /* Not an os_box(): the theme draws the bar that says where one is. */
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(o, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(o, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(o, 0, LV_PART_MAIN);
    lay(o, LV_FLEX_FLOW_COLUMN, gap);
    lv_obj_set_height(o, LV_PCT(100));
    lv_obj_set_flex_grow(o, 1);
    lv_obj_set_scroll_dir(o, LV_DIR_VER);
    return o;
}

lv_obj_t *os_pair(lv_obj_t *parent, const char *name, const char *value, uint32_t colour)
{
    lv_obj_t *row = os_row(parent, OS_TOUCH_GAP);
    os_label(row, name, &aether_font_20, OS_C_DIM);
    lv_obj_t *l = os_label(row, value, &aether_font_26, colour);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_set_flex_grow(l, 1);
    return l;
}
