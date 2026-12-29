#include "os_button.h"

#include <stdbool.h>

#include "aether_font.h"
#include "aether_icons.h"
#include "os_box.h"
#include "os_metrics.h"
#include "os_palette.h"

#define RADIUS   16
#define PAD      16
#define ICON_GAP 12

static bool in_a_row(const lv_obj_t *button)
{
    const lv_obj_t *p = lv_obj_get_parent(button);
    const lv_flex_flow_t f = lv_obj_get_style_flex_flow(p, LV_PART_MAIN);
    return lv_obj_get_style_layout(p, LV_PART_MAIN) == LV_LAYOUT_FLEX &&
           (f == LV_FLEX_FLOW_ROW || f == LV_FLEX_FLOW_ROW_REVERSE);
}

lv_obj_t *os_button_bare(
    lv_obj_t *parent, uint32_t fill, int32_t radius, lv_event_cb_t clicked, void *user_data)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(b, radius, LV_PART_MAIN);
    os_button_set_fill(b, fill);
    /* The theme greys a disabled control through a filter; these say it with
     * the palette. */
    lv_obj_set_style_color_filter_opa(b, LV_OPA_TRANSP, LV_STATE_DISABLED);
    lv_obj_set_style_bg_color(b, lv_color_hex(OS_C_CARD), LV_STATE_DISABLED);
    lv_obj_set_style_text_color(b, lv_color_hex(OS_C_FAINT), LV_STATE_DISABLED);
    if (clicked) {
        lv_obj_add_event_cb(b, clicked, LV_EVENT_CLICKED, user_data);
    }
    return b;
}

static lv_obj_t *words(
    lv_obj_t *parent, const char *text, uint32_t fill, lv_event_cb_t clicked, void *user_data)
{
    lv_obj_t *b = os_button_bare(parent, fill, RADIUS, clicked, user_data);
    lv_obj_set_size(b, LV_PCT(100), LV_SIZE_CONTENT);
    if (in_a_row(b)) {
        lv_obj_set_width(b, 0);
        lv_obj_set_flex_grow(b, 1);
    }
    lv_obj_set_style_min_height(b, OS_ROW_MIN, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(b, PAD, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(b, PAD / 2, LV_PART_MAIN);

    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text ? text : "");
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_font(l, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    /* Aligned, not laid out: a flex row as high as its content puts it at the
     * top of the minimum height instead of the middle. */
    lv_obj_center(l);
    return b;
}

lv_obj_t *os_button(lv_obj_t *parent, const char *text, lv_event_cb_t clicked, void *user_data)
{
    return words(parent, text, OS_C_BTN, clicked, user_data);
}

lv_obj_t *os_button_main(
    lv_obj_t *parent, const char *text, uint32_t accent, lv_event_cb_t clicked, void *user_data)
{
    return words(parent, text, accent, clicked, user_data);
}

lv_obj_t *os_button_quiet(lv_obj_t *parent, const char *text, lv_event_cb_t clicked, void *user_data)
{
    lv_obj_t *b = words(parent, text, OS_C_BTN, clicked, user_data);
    lv_obj_set_style_bg_opa(b, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_text_color(b, lv_color_hex(OS_C_LINK), LV_PART_MAIN);
    return b;
}

lv_obj_t *os_button_danger(lv_obj_t *parent, const char *text, lv_event_cb_t clicked, void *user_data)
{
    return words(parent, text, OS_C_BAD_FILL, clicked, user_data);
}

lv_obj_t *os_buttons(lv_obj_t *parent)
{
    return os_row(parent, OS_TOUCH_GAP);
}

/* The words are the button's last child: a symbol goes before them. */
static lv_obj_t *label_of(const lv_obj_t *button)
{
    return lv_obj_get_child(button, -1);
}

/* Beside a symbol the words are as wide as they are, so that both sit centred
 * together, until they no longer fit: then they wrap in what is left. */
static void icon_layout(lv_event_t *e)
{
    lv_obj_t *button = lv_event_get_current_target(e);
    lv_obj_t *icon = lv_obj_get_child(button, 0);
    lv_obj_t *l = label_of(button);
    lv_point_t face;
    lv_point_t size;
    lv_text_get_size(&face, lv_label_get_text(icon), &aether_icons_28, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_text_get_size(&size, lv_label_get_text(l), &aether_font_26, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    /* The symbol lives in the padding: a button as wide as its content only
     * counts a child that sits exactly in the middle. */
    lv_obj_set_style_pad_left(
        button, lv_obj_get_style_pad_right(button, LV_PART_MAIN) + face.x + ICON_GAP, LV_PART_MAIN);
    int32_t width = size.x;
    if (lv_obj_get_style_width(button, LV_PART_MAIN) != LV_SIZE_CONTENT) {
        const int32_t room = lv_obj_get_content_width(button);
        if (room > 0 && width > room) {
            width = room;
        }
    }
    lv_obj_set_width(l, width == size.x ? LV_SIZE_CONTENT : width);
    lv_obj_align(icon, LV_ALIGN_CENTER, -(width + face.x) / 2 - ICON_GAP, 0);
}

void os_button_set_text(lv_obj_t *button, const char *text)
{
    lv_label_set_text(label_of(button), text);
    if (lv_obj_get_child_count(button) > 1) {
        lv_obj_send_event(button, LV_EVENT_SIZE_CHANGED, NULL);
    }
}

void os_button_set_icon(lv_obj_t *button, const char *symbol)
{
    lv_obj_t *icon = lv_label_create(button);
    lv_label_set_text(icon, symbol);
    lv_obj_set_style_text_font(icon, &aether_icons_28, LV_PART_MAIN);
    lv_obj_move_to_index(icon, 0);
    lv_obj_add_event_cb(button, icon_layout, LV_EVENT_SIZE_CHANGED, NULL);
    lv_obj_send_event(button, LV_EVENT_SIZE_CHANGED, NULL);
}

void os_button_set_fill(lv_obj_t *button, uint32_t fill)
{
    lv_obj_set_style_bg_color(button, lv_color_hex(fill), LV_PART_MAIN);
    lv_obj_set_style_text_color(
        button, lv_color_hex(fill == OS_C_BTN ? OS_C_TEXT : os_palette_on(fill)), LV_PART_MAIN);
}

void os_button_fit(lv_obj_t *button)
{
    lv_obj_set_flex_grow(button, 0);
    lv_obj_set_width(button, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(button, PAD * 2, LV_PART_MAIN);
    lv_obj_set_width(label_of(button), LV_SIZE_CONTENT);
    if (lv_obj_get_child_count(button) > 1) {
        lv_obj_send_event(button, LV_EVENT_SIZE_CHANGED, NULL);
    }
}

static lv_obj_t *round_one(lv_obj_t *parent, const lv_font_t *font, const char *symbol, int32_t side,
    uint32_t fill, lv_event_cb_t clicked, void *user_data)
{
    lv_obj_t *b = os_button_bare(parent, fill, LV_RADIUS_CIRCLE, clicked, user_data);
    lv_obj_set_size(b, side, side);
    os_touch_reach(b, side, side);
    lv_obj_set_style_pad_all(b, 0, LV_PART_MAIN);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, symbol);
    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_center(l);
    return b;
}

lv_obj_t *os_button_icon(lv_obj_t *parent, os_face_t face, const char *symbol, uint32_t fill,
    lv_event_cb_t clicked, void *user_data)
{
    return round_one(parent, face == OS_FACE_AETHER ? &aether_icons_40 : &aether_font_32, symbol, OS_ROW_MIN,
        fill, clicked, user_data);
}

lv_obj_t *os_button_icon_small(lv_obj_t *parent, os_face_t face, const char *symbol, uint32_t fill,
    lv_event_cb_t clicked, void *user_data)
{
    return round_one(parent, face == OS_FACE_AETHER ? &aether_icons_28 : &aether_font_26, symbol, OS_CHIP_H,
        fill, clicked, user_data);
}
