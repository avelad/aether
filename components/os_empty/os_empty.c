#include "os_empty.h"

#include "aether_font.h"
#include "os_label.h"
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

    lv_obj_t *t = os_label_wrap(box, title, &aether_font_26, OS_C_TEXT);
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);

    /* Absent rather than blank: an empty label still takes a row. */
    if (hint != NULL && hint[0] != '\0') {
        lv_obj_t *h = os_label_wrap(box, hint, &aether_font_20, OS_C_DIM);
        lv_obj_set_style_text_align(h, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    }
    return box;
}
