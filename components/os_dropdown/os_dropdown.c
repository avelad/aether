#include "os_dropdown.h"

#include "aether_font.h"
#include "os_box.h"
#include "os_label.h"
#include "os_metrics.h"
#include "os_palette.h"

#define RADIUS 16
#define BORDER 2
#define PAD    20
#define SHORT  40 /* room for an answer of one figure */
#define ARROW  60 /* what the arrow takes, at the right */
#define LINE   32 /* aether_font_26 */
#define FITTED 1  /* a user flag; os_core has 0 */
#define EDGE   8  /* from the open list to the edge of the screen */

/* The open list, inside the screen: LVGL lines its left edge up with the box,
 * so a list wider than a box at the right would leave the glass. Later than
 * LV_EVENT_READY, which comes before the list has a size. */
static void list_place(void *arg)
{
    lv_obj_t *list = arg;
    if (!list || !lv_obj_is_valid(list) || !lv_obj_is_in_widget_tree(list)) {
        return;
    }
    const int32_t screen = lv_display_get_horizontal_resolution(NULL);
    lv_obj_update_layout(list);
    if (lv_obj_get_width(list) > screen - 2 * EDGE) {
        lv_obj_set_width(list, screen - 2 * EDGE);
        lv_obj_update_layout(list);
    }
    const int32_t most = screen - EDGE - lv_obj_get_width(list);
    lv_obj_set_x(list, LV_CLAMP(EDGE, lv_obj_get_x(list), most));
}

static void opened_cb(lv_event_t *e)
{
    lv_async_call(list_place, lv_dropdown_get_list(lv_event_get_current_target(e)));
}

lv_obj_t *os_dropdown(
    lv_obj_t *parent, const char *options, uint32_t selected, lv_event_cb_t changed, void *user_data)
{
    lv_obj_t *d = lv_dropdown_create(parent);
    os_fill_width(d);
    lv_obj_set_height(d, OS_ROW_MIN);
    lv_obj_set_style_text_font(d, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_color(d, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
    lv_obj_set_style_bg_color(d, lv_color_hex(OS_C_CARD), LV_PART_MAIN);
    lv_obj_set_style_radius(d, RADIUS, LV_PART_MAIN);
    lv_obj_set_style_border_width(d, BORDER, LV_PART_MAIN);
    lv_obj_set_style_border_color(d, lv_color_hex(OS_C_LINE), LV_PART_MAIN);
    lv_obj_set_style_pad_ver(d, (OS_ROW_MIN - LINE) / 2 - BORDER, LV_PART_MAIN);
    lv_obj_set_style_pad_left(d, PAD, LV_PART_MAIN);
    /* LVGL draws its own symbol over the end of a long answer: both reach the
     * same edge. This arrow has its place kept, and LVGL's goes unseen: without
     * one it would centre the text. */
    lv_obj_set_style_text_opa(d, LV_OPA_TRANSP, LV_PART_INDICATOR);
    lv_obj_set_style_pad_right(d, ARROW, LV_PART_MAIN);
    lv_obj_align(os_label(d, LV_SYMBOL_DOWN, &aether_font_26, OS_C_DIM), LV_ALIGN_RIGHT_MID, ARROW - PAD, 0);

    lv_obj_t *list = lv_dropdown_get_list(d);
    const lv_style_selector_t chosen = (lv_style_selector_t)LV_PART_SELECTED | (lv_style_selector_t)LV_STATE_CHECKED;
    lv_obj_set_style_text_font(list, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_font(list, &aether_font_26, LV_PART_SELECTED);
    lv_obj_set_style_text_color(list, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
    /* Every answer is a row for a finger. */
    lv_obj_set_style_text_line_space(list, OS_ROW_MIN - LINE, LV_PART_MAIN);
    lv_obj_set_style_max_height(list, LV_PCT(70), LV_PART_MAIN);
    lv_obj_set_style_bg_color(list, lv_color_hex(OS_C_SHEET), LV_PART_MAIN);
    lv_obj_set_style_border_color(list, lv_color_hex(OS_C_LINE), LV_PART_MAIN);
    lv_obj_set_style_radius(list, RADIUS, LV_PART_MAIN);
    lv_obj_set_style_bg_color(list, lv_color_hex(OS_C_BLUE_DIM), chosen);
    lv_obj_set_style_text_color(list, lv_color_hex(OS_C_WHITE), chosen);

    if (options) {
        os_dropdown_set(d, options, selected);
    }
    lv_obj_add_event_cb(d, opened_cb, LV_EVENT_READY, NULL);
    if (changed) {
        lv_obj_add_event_cb(d, changed, LV_EVENT_VALUE_CHANGED, user_data);
    }
    return d;
}

void os_dropdown_fit(lv_obj_t *dropdown)
{
    lv_point_t size;
    lv_text_get_size(&size, lv_dropdown_get_options(dropdown), &aether_font_26, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    /* Past half the screen the name of the line has nowhere to go. */
    const int32_t most = lv_display_get_horizontal_resolution(NULL) / 2;
    lv_obj_set_flex_grow(dropdown, 0);
    /* Clear of the line under the row it ends. */
    lv_obj_set_height(dropdown, OS_TOUCH_FLOOR);
    lv_obj_set_style_pad_ver(dropdown, (OS_TOUCH_FLOOR - LINE) / 2 - BORDER, LV_PART_MAIN);
    lv_obj_set_width(dropdown, LV_MIN(LV_MAX(size.x, SHORT) + PAD + ARROW + 2 * BORDER, most));
    lv_obj_set_user_flag(dropdown, FITTED, true);
}

void os_dropdown_set(lv_obj_t *dropdown, const char *options, uint32_t selected)
{
    lv_dropdown_set_options(dropdown, options);
    lv_dropdown_set_selected(dropdown, selected);
    if (lv_obj_get_user_flag(dropdown, FITTED)) {
        os_dropdown_fit(dropdown);
    }
}
