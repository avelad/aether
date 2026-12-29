#include "os_switch.h"

#include "aether_font.h"
#include "os_box.h"
#include "os_label.h"
#include "os_metrics.h"
#include "os_palette.h"

#define SWITCH_W 88
#define SWITCH_H 48

lv_obj_t *os_switch(lv_obj_t *parent, bool on, uint32_t accent, lv_event_cb_t changed, void *user_data)
{
    lv_obj_t *sw = lv_switch_create(parent);
    lv_obj_set_size(sw, SWITCH_W, SWITCH_H);
    os_touch_reach(sw, SWITCH_W, SWITCH_H);
    lv_obj_set_style_bg_color(sw, lv_color_hex(OS_C_OFF), LV_PART_MAIN);
    lv_obj_set_style_bg_color(sw, lv_color_hex(accent),
        (lv_style_selector_t)LV_PART_INDICATOR | (lv_style_selector_t)LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(sw, lv_color_hex(OS_C_WHITE), LV_PART_KNOB);
    lv_obj_set_state(sw, LV_STATE_CHECKED, on);
    if (changed) {
        lv_obj_add_event_cb(sw, changed, LV_EVENT_VALUE_CHANGED, user_data);
    }
    return sw;
}

/* A press on the switch does not bubble, so one tap never toggles twice. */
static void row_clicked(lv_event_t *e)
{
    lv_obj_t *sw = lv_event_get_user_data(e);
    if (lv_obj_has_state(sw, LV_STATE_DISABLED)) {
        return;
    }
    lv_obj_set_state(sw, LV_STATE_CHECKED, !lv_obj_has_state(sw, LV_STATE_CHECKED));
    lv_obj_send_event(sw, LV_EVENT_VALUE_CHANGED, NULL);
}

lv_obj_t *os_switch_in(lv_obj_t *row, bool on, uint32_t accent, lv_event_cb_t changed, void *user_data)
{
    lv_obj_t *sw = os_switch(row, on, accent, changed, user_data);
    lv_obj_set_clickable(row, true);
    lv_obj_add_event_cb(row, row_clicked, LV_EVENT_CLICKED, sw);
    return sw;
}

lv_obj_t *os_switch_row(lv_obj_t *parent, const char *text, const char *note, bool on, uint32_t accent,
    lv_event_cb_t changed, void *user_data)
{
    lv_obj_t *row = os_row(parent, OS_TOUCH_GAP);
    lv_obj_set_style_min_height(row, OS_ROW_MIN, LV_PART_MAIN);
    lv_obj_t *words = os_column(row, 4);
    lv_obj_set_width(words, 0);
    lv_obj_set_flex_grow(words, 1);
    os_label_wrap(words, text, &aether_font_26, OS_C_TEXT);
    if (note) {
        os_label_wrap(words, note, &aether_font_20, OS_C_DIM);
    }
    return os_switch_in(row, on, accent, changed, user_data);
}
