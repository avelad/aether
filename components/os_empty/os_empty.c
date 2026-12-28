#include "os_empty.h"

#include "aether_font.h"
#include "os_palette.h"

#define EMPTY_PAD    48
#define EMPTY_MARGIN 32          /* §6: the screen margin */

lv_obj_t *os_empty(lv_obj_t *parent, const char *title, const char *hint)
{
    if (parent == NULL || title == NULL) {
        return NULL;
    }

    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_set_width(box, LV_PCT(100));
    lv_obj_set_height(box, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(box, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(box, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(box, EMPTY_MARGIN, LV_PART_MAIN);
    lv_obj_set_style_pad_top(box, EMPTY_PAD, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(box, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(box, 16, LV_PART_MAIN);   /* §6: `s` */
    lv_obj_set_scrollable(box, false);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *t = lv_label_create(box);
    lv_label_set_text(t, title);
    lv_label_set_long_mode(t, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(t, LV_PCT(100));
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_font(t, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_color(t, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);

    /* Absent rather than blank: an empty label still takes a row. */
    if (hint != NULL && hint[0] != '\0') {
        lv_obj_t *h = lv_label_create(box);
        lv_label_set_text(h, hint);
        lv_label_set_long_mode(h, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(h, LV_PCT(100));
        lv_obj_set_style_text_align(h, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_obj_set_style_text_font(h, &aether_font_20, LV_PART_MAIN);
        lv_obj_set_style_text_color(h, lv_color_hex(OS_C_DIM), LV_PART_MAIN);
    }
    return box;
}
