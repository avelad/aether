#include "os_tabs.h"

#include "aether_font.h"
#include "os_metrics.h"
#include "os_palette.h"

#define UNDERLINE 4
#define PAD_X     10 /* at each side of a tab's words, at the least */
#define GAP       8  /* between the words and the count */

/* What a tab's words and its count take, with the words in `font`. */
static int32_t content_width(lv_obj_t *tab, const lv_font_t *font)
{
    int32_t w = 2 * PAD_X;
    for (int i = 0; i < (int)lv_obj_get_child_count(tab); i++) {
        lv_obj_t *l = lv_obj_get_child(tab, i);
        lv_point_t size;
        lv_text_get_size(&size, lv_label_get_text(l), i == 0 ? font : &aether_font_16, 0, 0, LV_COORD_MAX,
            LV_TEXT_FLAG_NONE);
        w += i == 0 ? size.x : GAP + LV_MAX(size.x + 12, 28);
    }
    return w;
}

/* The widths depend on the bar's own and on the words alone, and the bar's
 * height is fixed: a layout pass that calls this settles in the next one. */
static void fit(lv_obj_t *tabs)
{
    const int n = (int)lv_obj_get_child_count(tabs);
    const int32_t room = lv_obj_get_content_width(tabs);
    if (n == 0 || room <= 0) {
        return;
    }
    const lv_font_t *font = &aether_font_26;
    int32_t sum = 0;
    int32_t widest = 0;
    for (int pass = 0; pass < 2; pass++) {
        sum = 0;
        widest = 0;
        for (int i = 0; i < n; i++) {
            const int32_t w = content_width(lv_obj_get_child(tabs, i), font);
            sum += w;
            widest = LV_MAX(widest, w);
        }
        if (sum <= room || pass == 1) {
            break;
        }
        font = &aether_font_20;
    }
    const int32_t spare = LV_MAX((room - sum) / n, 0);
    for (int i = 0; i < n; i++) {
        lv_obj_t *tab = lv_obj_get_child(tabs, i);
        lv_obj_set_style_text_font(lv_obj_get_child(tab, 0), font, LV_PART_MAIN);
        lv_obj_set_width(tab, widest * n <= room ? room / n : content_width(tab, font) + spare);
    }
}

static void fit_cb(lv_event_t *e)
{
    fit(lv_event_get_current_target_obj(e));
}

static void paint(lv_obj_t *tab, bool on)
{
    lv_obj_set_style_border_opa(tab, on ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_text_color(
        lv_obj_get_child(tab, 0), lv_color_hex(on ? OS_C_TEXT : OS_C_DIM), LV_PART_MAIN);
}

lv_obj_t *os_tabs(lv_obj_t *parent, uint32_t accent)
{
    lv_obj_t *r = lv_obj_create(parent);
    lv_obj_remove_style_all(r);
    /* The hairline is inside the height, and a tab is the whole floor. */
    lv_obj_set_size(r, LV_PCT(100), OS_TOUCH_FLOOR + 1);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_scroll_dir(r, LV_DIR_HOR);
    lv_obj_set_scrollbar_mode(r, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_border_side(r, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_border_width(r, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(r, lv_color_hex(OS_C_LINE), LV_PART_MAIN);
    /* Never drawn, its width is zero: where os_tab() reads the accent. */
    lv_obj_set_style_outline_color(r, lv_color_hex(accent), LV_PART_MAIN);
    lv_obj_add_event_cb(r, fit_cb, LV_EVENT_SIZE_CHANGED, NULL);
    return r;
}

lv_obj_t *os_tab(lv_obj_t *tabs, const char *text, bool on, lv_event_cb_t clicked, void *user_data)
{
    lv_obj_t *t = lv_button_create(tabs);
    lv_obj_remove_style_all(t);
    lv_obj_set_size(t, LV_SIZE_CONTENT, LV_PCT(100));
    lv_obj_set_flex_flow(t, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(t, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(t, GAP, LV_PART_MAIN);
    lv_obj_set_style_border_side(t, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_border_width(t, UNDERLINE, LV_PART_MAIN);
    lv_obj_set_style_border_color(t, lv_obj_get_style_outline_color(tabs, LV_PART_MAIN), LV_PART_MAIN);
    lv_obj_set_style_bg_color(t, lv_color_hex(OS_C_BTN), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(t, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_label_set_text(lv_label_create(t), text);
    paint(t, on);
    if (clicked) {
        lv_obj_add_event_cb(t, clicked, LV_EVENT_CLICKED, user_data);
    }
    fit(tabs);
    return t;
}

void os_tabs_set(lv_obj_t *tabs, int index)
{
    for (int i = 0; i < (int)lv_obj_get_child_count(tabs); i++) {
        paint(lv_obj_get_child(tabs, i), i == index);
    }
    if (index >= 0 && index < (int)lv_obj_get_child_count(tabs)) {
        lv_obj_scroll_to_view(lv_obj_get_child(tabs, index), LV_ANIM_OFF);
    }
}

void os_tab_count(lv_obj_t *tab, int count)
{
    lv_obj_t *l = lv_obj_get_child_count(tab) > 1 ? lv_obj_get_child(tab, 1) : NULL;
    if (count <= 0) {
        if (l) {
            lv_obj_delete(l);
        }
    } else {
        if (!l) {
            const lv_color_t fill = lv_obj_get_style_border_color(tab, LV_PART_MAIN);
            l = lv_label_create(tab);
            lv_obj_set_style_text_font(l, &aether_font_16, LV_PART_MAIN);
            lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
            lv_obj_set_style_text_color(
                l, lv_color_hex(os_palette_on(lv_color_to_u32(fill) & OS_C_WHITE)), LV_PART_MAIN);
            lv_obj_set_style_bg_color(l, fill, LV_PART_MAIN);
            lv_obj_set_style_bg_opa(l, LV_OPA_COVER, LV_PART_MAIN);
            lv_obj_set_style_radius(l, LV_RADIUS_CIRCLE, LV_PART_MAIN);
            lv_obj_set_style_pad_hor(l, 6, LV_PART_MAIN);
            lv_obj_set_style_min_width(l, 28, LV_PART_MAIN);
        }
        lv_label_set_text_fmt(l, "%d", count);
    }
    fit(lv_obj_get_parent(tab));
}
