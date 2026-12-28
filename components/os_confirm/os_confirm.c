#include "os_confirm.h"

#include "aether_font.h"
#include "os_i18n.h"
#include "os_metrics.h"
#include "os_modal.h"
#include "os_palette.h"

#include "os_confirm_i18n_T.inc"

/* One modal at a time, so one answer. */
static void (*s_yes)(void *arg);
static void *s_arg;

static const char *T(int id)
{
    return T_STR[os_i18n_lang()][id];
}

static void no_cb(lv_event_t *e)
{
    (void)e;
    os_modal_close();
}

static void yes_cb(lv_event_t *e)
{
    (void)e;
    os_modal_close();
    s_yes(s_arg);
}

static void words(lv_obj_t *card, const char *str, const lv_font_t *font, uint32_t color)
{
    if (!str || !str[0]) {
        return;
    }
    lv_obj_t *l = lv_label_create(card);
    lv_label_set_text(l, str);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(color), LV_PART_MAIN);
}

static void button(lv_obj_t *row, const char *str, uint32_t bg, uint32_t fg, lv_event_cb_t cb)
{
    lv_obj_t *b = lv_button_create(row);
    lv_obj_set_size(b, 0, LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(b, OS_ROW_MIN, LV_PART_MAIN);
    lv_obj_set_flex_grow(b, 1);
    lv_obj_set_style_radius(b, 16, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_pad_all(b, 8, LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, str);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_font(l, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(fg), LV_PART_MAIN);
    lv_obj_center(l);
}

static lv_obj_t *actions(lv_obj_t *card)
{
    lv_obj_t *row = lv_obj_create(card);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, OS_TOUCH_GAP, LV_PART_MAIN);
    lv_obj_set_style_pad_top(row, 8, LV_PART_MAIN);
    return row;
}

void os_confirm(const os_confirm_t *q)
{
    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
    lv_obj_set_style_pad_row(card, 16, LV_PART_MAIN);
    words(card, q->question, &aether_font_32, OS_C_TEXT);
    words(card, q->name, &aether_font_26, OS_C_TEXT);
    words(card, q->detail ? q->detail : T(T_FOR_GOOD), &aether_font_20, OS_C_DIM);

    lv_obj_t *row = actions(card);
    s_yes = q->yes;
    s_arg = q->arg;
    button(row, T(T_CANCEL), OS_C_BTN, OS_C_TEXT, no_cb);
    static const int VERB[] = {T_DELETE, T_REMOVE, T_FORGET, T_CLEAR};
    button(row, T(VERB[q->verb]), OS_C_BAD_DIM, OS_C_BAD, yes_cb);
}

void os_confirm_failed(const char *title, const char *detail)
{
    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
    lv_obj_set_style_pad_row(card, 16, LV_PART_MAIN);
    words(card, title, &aether_font_32, OS_C_TEXT);
    words(card, detail, &aether_font_20, OS_C_DIM);
    button(actions(card), T(T_CLOSE), OS_C_BTN, OS_C_TEXT, no_cb);
}
