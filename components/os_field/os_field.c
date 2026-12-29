#include "os_field.h"

#include <stdbool.h>

#include "aether_font.h"
#include "aether_icons.h"
#include "os_box.h"
#include "os_input.h"
#include "os_label.h"
#include "os_metrics.h"
#include "os_palette.h"

#define RADIUS   16
#define BORDER   2
#define PAD      20
#define LINE     32 /* aether_font_26 */
#define SIDE     72 /* what an icon at either end takes */
#define LONG_H   160
#define CAPTION  8

static lv_obj_t *textarea(lv_obj_t *parent, const char *value, uint32_t max, uint32_t accent, bool several)
{
    lv_obj_t *t = lv_textarea_create(parent);
    lv_textarea_set_one_line(t, !several);
    if (max) {
        lv_textarea_set_max_length(t, max);
    }
    /* After one_line, which makes the height the content's. */
    lv_obj_set_height(t, several ? LONG_H : OS_ROW_MIN);
    lv_obj_set_scrollbar_mode(t, several ? LV_SCROLLBAR_MODE_AUTO : LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_text_font(t, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_color(t, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
    lv_obj_set_style_text_color(t, lv_color_hex(OS_C_FAINT), LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_style_bg_color(t, lv_color_hex(OS_C_CARD), LV_PART_MAIN);
    lv_obj_set_style_radius(t, RADIUS, LV_PART_MAIN);
    lv_obj_set_style_border_width(t, BORDER, LV_PART_MAIN);
    lv_obj_set_style_border_color(t, lv_color_hex(OS_C_LINE), LV_PART_MAIN);
    lv_obj_set_style_border_color(t, lv_color_hex(accent), LV_STATE_FOCUSED);
    lv_obj_set_style_pad_hor(t, PAD, LV_PART_MAIN);
    /* One line sits in the middle: a textarea starts its text at the top. */
    lv_obj_set_style_pad_ver(t, several ? PAD : (OS_ROW_MIN - LINE) / 2 - BORDER, LV_PART_MAIN);
    lv_textarea_set_text(t, value ? value : "");
    return t;
}

/* A place at one end of the field that the text passes under and does not
 * scroll away. */
static lv_obj_t *side(lv_obj_t *field, bool right, int32_t width)
{
    lv_obj_t *o = os_box_fill(field, OS_C_CARD, RADIUS - BORDER);
    lv_obj_set_floating(o, true);
    lv_obj_set_size(o, width, OS_ROW_MIN - 2 * BORDER);
    if (right) {
        lv_obj_set_style_pad_right(field, width, LV_PART_MAIN);
        lv_obj_align(o, LV_ALIGN_RIGHT_MID, width, 0);
    } else {
        lv_obj_set_style_pad_left(field, width, LV_PART_MAIN);
        lv_obj_align(o, LV_ALIGN_LEFT_MID, -width, 0);
    }
    return o;
}

static lv_obj_t *side_button(lv_obj_t *field, const char *symbol, lv_event_cb_t clicked)
{
    lv_obj_t *o = side(field, true, SIDE);
    lv_obj_center(os_label(o, symbol, &aether_font_26, OS_C_DIM));
    lv_obj_set_clickable(o, true);
    lv_obj_set_ext_click_area(o, (OS_TOUCH_FLOOR - SIDE) / 2);
    lv_obj_add_event_cb(o, clicked, LV_EVENT_CLICKED, field);
    return o;
}

static void eye_cb(lv_event_t *e)
{
    lv_obj_t *field = lv_event_get_user_data(e);
    const bool hide = !lv_textarea_get_password_mode(field);
    lv_textarea_set_password_mode(field, hide);
    lv_label_set_text(lv_obj_get_child(lv_event_get_current_target(e), 0), hide ? LV_SYMBOL_EYE_OPEN : LV_SYMBOL_EYE_CLOSE);
}

static void typed_cb(lv_event_t *e)
{
    os_field_error(lv_event_get_current_target(e), NULL);
}

lv_obj_t *os_field(lv_obj_t *parent, const char *caption, os_field_kind_t kind, const char *value,
    uint32_t max, uint32_t accent)
{
    lv_obj_t *column = os_column(parent, CAPTION);
    os_fill_width(column);
    if (caption) {
        os_label_wrap(column, caption, &aether_font_20, OS_C_DIM);
    }
    lv_obj_t *t = textarea(column, value, max, accent, kind == OS_FIELD_LONG);
    lv_obj_set_width(t, LV_PCT(100));
    lv_textarea_set_password_mode(t, kind == OS_FIELD_SECRET || kind == OS_FIELD_PIN);
    if (kind == OS_FIELD_PIN) {
        lv_textarea_set_accepted_chars(t, "0123456789");
    }
    if (kind == OS_FIELD_NUMBER || kind == OS_FIELD_PIN) {
        os_input_bind_number(t);
    } else if (kind == OS_FIELD_LONG) {
        os_input_bind_multiline(t);
    } else {
        os_input_bind(t);
        os_input_set_autocap(t, kind == OS_FIELD_NAME);
    }
    if (kind == OS_FIELD_SECRET) {
        side_button(t, LV_SYMBOL_EYE_OPEN, eye_cb);
    }
    lv_obj_add_event_cb(t, typed_cb, LV_EVENT_VALUE_CHANGED, NULL);
    return t;
}

void os_field_unit(lv_obj_t *field, const char *unit)
{
    lv_point_t size;
    lv_text_get_size(&size, unit, &aether_font_26, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_obj_center(os_label(side(field, true, size.x + 2 * PAD), unit, &aether_font_26, OS_C_DIM));
}

void os_field_error(lv_obj_t *field, const char *why)
{
    lv_obj_t *column = lv_obj_get_parent(field);
    lv_obj_t *last = lv_obj_get_child(column, -1);
    if (last != field) {
        lv_obj_delete(last);
        lv_obj_remove_local_style_prop(field, LV_STYLE_BORDER_COLOR, LV_STATE_USER_1);
        lv_obj_remove_state(field, LV_STATE_USER_1);
    }
    if (why && why[0]) {
        /* Above the focus's accent: the state with the higher bit wins. */
        lv_obj_set_style_border_color(field, lv_color_hex(OS_C_BAD), LV_STATE_USER_1);
        lv_obj_add_state(field, LV_STATE_USER_1);
        os_label_wrap(column, why, &aether_font_20, OS_C_BAD);
    }
}

/* ------------------------------------------------------------------ search */

static void cross_show(lv_obj_t *field)
{
    lv_obj_set_hidden(lv_obj_get_child(field, -1), lv_textarea_get_text(field)[0] == '\0');
}

static void searched_cb(lv_event_t *e)
{
    cross_show(lv_event_get_current_target(e));
}

static void cross_cb(lv_event_t *e)
{
    /* Setting the text tells the list itself. */
    lv_textarea_set_text(lv_event_get_user_data(e), "");
}

lv_obj_t *os_search(lv_obj_t *parent, const char *hint, const char *query, uint32_t max, uint32_t accent,
    lv_event_cb_t changed, void *user_data)
{
    lv_obj_t *t = textarea(parent, query, max, accent, false);
    os_fill_width(t);
    lv_textarea_set_placeholder_text(t, hint);
    lv_obj_center(os_label(side(t, false, SIDE), AETHER_SYM_SEARCH, &aether_icons_28, OS_C_DIM));
    side_button(t, LV_SYMBOL_CLOSE, cross_cb);
    cross_show(t);
    lv_obj_add_event_cb(t, searched_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(t, changed, LV_EVENT_VALUE_CHANGED, user_data);
    os_input_bind(t);
    return t;
}
