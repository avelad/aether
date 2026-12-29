#include "os_item.h"

#include "aether_font.h"
#include "aether_icons.h"
#include "os_box.h"
#include "os_label.h"
#include "os_metrics.h"
#include "os_palette.h"
#include "os_swipe.h"

#define ICON_BOX 56
#define GAP      16
#define BAR      12 /* at the right, clear of the list's scroll bar */
#define LINES    4  /* between the title and what is under it */
#define PAD_MORE 14 /* over and under three lines */

/* The column with the texts, wherever the app has put its own things. */
#define WORDS 1 /* a user flag; os_core has 0 */

static lv_obj_t *words(lv_obj_t *row)
{
    for (int i = 0; i < (int)lv_obj_get_child_count(row); i++) {
        lv_obj_t *o = lv_obj_get_child(row, i);
        if (lv_obj_get_user_flag(o, WORDS)) {
            return o;
        }
    }
    return NULL;
}

static lv_obj_t *dim_line(lv_obj_t *column, const char *text)
{
    lv_obj_t *l = os_label_wrap(column, text, &aether_font_20, OS_C_DIM);
    os_label_cut(l);
    /* Dots need a height to stop at. */
    lv_obj_set_height(l, lv_font_get_line_height(&aether_font_20));
    return l;
}

lv_obj_t *os_item(lv_obj_t *parent, const os_item_t *item)
{
    lv_obj_t *r = item->deleted ? os_swipe_row_create(parent, item->deleted, NULL, item->user_data) : os_box(parent);
    lv_obj_set_size(r, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(r, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_right(r, BAR, LV_PART_MAIN);
    lv_obj_set_style_pad_column(r, GAP, LV_PART_MAIN);
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_border_width(r, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(r, lv_color_hex(OS_C_LINE), LV_PART_MAIN);
    if (item->chosen) {
        lv_obj_set_style_bg_color(r, lv_color_hex(OS_C_BLUE_DIM), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(r, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_radius(r, GAP, LV_PART_MAIN);
        lv_obj_set_style_border_width(r, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(r, GAP, LV_PART_MAIN);
    }
    if (item->clicked) {
        lv_obj_set_clickable(r, true);
        lv_obj_set_style_bg_color(r, lv_color_hex(OS_C_BTN), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(r, LV_OPA_COVER, LV_STATE_PRESSED);
        lv_obj_add_event_cb(r, item->clicked, LV_EVENT_CLICKED, item->user_data);
    }
    if (item->icon) {
        lv_obj_t *box = os_box_fill(r, OS_C_BTN, GAP);
        lv_obj_set_size(box, ICON_BOX, ICON_BOX);
        lv_obj_center(os_label(box, item->icon, &aether_icons_28, item->tint ? item->tint : OS_C_DIM));
    }
    lv_obj_t *column = os_column(r, LINES);
    lv_obj_set_user_flag(column, WORDS, true);
    os_fill_width(column);
    os_label_scroll(os_label_wrap(column, item->title, &aether_font_26, OS_C_TEXT));
    if (item->note) {
        dim_line(column, item->note);
    }
    return r;
}

void os_item_arrow(lv_obj_t *row)
{
    os_label(row, AETHER_SYM_CHEVRON, &aether_icons_28, OS_C_FAINT);
}

lv_obj_t *os_item_side(lv_obj_t *row)
{
    lv_obj_t *side = os_column(row, LINES);
    lv_obj_set_width(side, LV_SIZE_CONTENT);
    lv_obj_set_flex_align(side, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    return side;
}

lv_obj_t *os_item_more(lv_obj_t *row, const char *text)
{
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_ver(row, PAD_MORE, LV_PART_MAIN);
    return dim_line(words(row), text);
}

lv_obj_t *os_item_title(lv_obj_t *row)
{
    return lv_obj_get_child(words(row), 0);
}

lv_obj_t *os_item_note(lv_obj_t *row)
{
    return lv_obj_get_child(words(row), 1);
}
