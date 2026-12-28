#include "os_chips.h"

#include <stdio.h>
#include <string.h>

#include "aether_font.h"
#include "aether_icons.h"
#include "os_i18n.h"
#include "os_metrics.h"
#include "os_modal.h"
#include "os_palette.h"

#include "os_chips_i18n_T.inc"

#define PAD_X     16 /* two tabs and the filter and sort chips share a row upright */
#define PAD_TIGHT 12

static const char *T(int id)
{
    return T_STR[os_i18n_lang()][id];
}

/* ---------------------------------------------------------------- the chip */

/* The accent travels in the chip's outline colour, which is never drawn (its
 * width is zero): a chip needs no allocation of its own to be repainted. */
static uint32_t accent_of(lv_obj_t *chip)
{
    return lv_color_to_u32(lv_obj_get_style_outline_color(chip, LV_PART_MAIN)) & OS_C_WHITE;
}

static bool chip_on(lv_obj_t *chip)
{
    return !lv_color_eq(lv_obj_get_style_bg_color(chip, LV_PART_MAIN), lv_color_hex(OS_C_BTN));
}

void os_chip_set(lv_obj_t *chip, bool on)
{
    const uint32_t fill = on ? accent_of(chip) : OS_C_BTN;
    lv_obj_set_style_bg_color(chip, lv_color_hex(fill), LV_PART_MAIN);
    lv_obj_set_style_text_color(chip, lv_color_hex(on ? os_palette_on(fill) : OS_C_TEXT), LV_PART_MAIN);
}

void os_chip_set_text(lv_obj_t *chip, const char *text)
{
    lv_obj_t *l = lv_obj_get_child(chip, -1);
    if (strcmp(lv_label_get_text(l), text) != 0) {
        lv_label_set_text(l, text);
    }
}

void os_chip_icon(lv_obj_t *chip, const char *symbol)
{
    lv_obj_t *l = lv_label_create(chip);
    lv_label_set_text(l, symbol);
    lv_obj_set_style_text_font(l, &aether_icons_28, LV_PART_MAIN);
    lv_obj_move_to_index(l, 0);
}

void os_chip_disable(lv_obj_t *chip)
{
    lv_obj_set_style_opa(chip, LV_OPA_40, LV_PART_MAIN);
    lv_obj_set_clickable(chip, false);
}

void os_chip_tight(lv_obj_t *chip)
{
    lv_obj_set_style_text_font(lv_obj_get_child(chip, -1), &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(chip, PAD_TIGHT, LV_PART_MAIN);
}

lv_obj_t *os_chip(
    lv_obj_t *parent, const char *text, bool on, uint32_t accent, lv_event_cb_t clicked, void *user_data)
{
    lv_obj_t *c = lv_button_create(parent);
    lv_obj_set_height(c, OS_CHIP_H);
    lv_obj_set_style_min_width(c, OS_CHIP_H, LV_PART_MAIN); /* a short word still gets the 88 px reach */
    lv_obj_set_ext_click_area(c, OS_CHIP_EXT);
    lv_obj_set_style_radius(c, OS_CHIP_H / 2, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(c, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(c, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(c, PAD_X, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(c, 0, LV_PART_MAIN);
    lv_obj_set_style_outline_width(c, 0, LV_PART_MAIN);
    lv_obj_set_style_outline_color(c, lv_color_hex(accent), LV_PART_MAIN);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(c, 8, LV_PART_MAIN);
    lv_obj_t *l = lv_label_create(c);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, &aether_font_26, LV_PART_MAIN);
    os_chip_set(c, on);
    if (clicked) {
        lv_obj_add_event_cb(c, clicked, LV_EVENT_CLICKED, user_data);
    }
    return c;
}

lv_obj_t *os_chips(lv_obj_t *parent)
{
    lv_obj_t *r = lv_obj_create(parent);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_clickable(r, false);
    lv_obj_set_scrollable(r, false);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_column(r, OS_CHIP_GAP, LV_PART_MAIN);
    lv_obj_set_style_pad_row(r, OS_CHIP_GAP, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(r, OS_CHIP_EXT, LV_PART_MAIN);
    return r;
}

/* -------------------------------------------------------- filter and sort */

static void named(lv_obj_t *chip, const char *chosen, int usual)
{
    os_chip_set_text(chip, chosen ? chosen : T(usual));
    os_chip_set(chip, chosen != NULL);
}

void os_chip_filter_set(lv_obj_t *chip, const char *chosen)
{
    named(chip, chosen, T_FILTER);
}

void os_chip_sort_set(lv_obj_t *chip, const char *chosen)
{
    named(chip, chosen, T_SORT);
}

lv_obj_t *os_chip_filter(
    lv_obj_t *parent, const char *chosen, uint32_t accent, lv_event_cb_t clicked, void *user_data)
{
    return os_chip(parent, chosen ? chosen : T(T_FILTER), chosen != NULL, accent, clicked, user_data);
}

lv_obj_t *os_chip_sort(
    lv_obj_t *parent, const char *chosen, uint32_t accent, lv_event_cb_t clicked, void *user_data)
{
    return os_chip(parent, chosen ? chosen : T(T_SORT), chosen != NULL, accent, clicked, user_data);
}

lv_obj_t *os_chip_filter_clear(lv_obj_t *parent, uint32_t accent, lv_event_cb_t clicked, void *user_data)
{
    return os_chip(parent, T(T_CLEAR), false, accent, clicked, user_data);
}

lv_obj_t *os_chip_retry(lv_obj_t *parent, uint32_t accent, lv_event_cb_t clicked, void *user_data)
{
    return os_chip(parent, T(T_RETRY), false, accent, clicked, user_data);
}

/* ---------------------------------------------------------------- the sheet */

/* One sheet at a time, as os_modal has it. */
static struct {
    os_choice_cb_t cb;
    void *user_data;
    bool several[OS_CHOICE_GROUPS];
    bool stays;
} s_sheet;

static void answer_cb(lv_event_t *e)
{
    const uintptr_t at = (uintptr_t)lv_event_get_user_data(e);
    lv_obj_t *chip = lv_event_get_current_target_obj(e);
    lv_obj_t *row = lv_obj_get_parent(chip);
    const os_choice_cb_t cb = s_sheet.cb;
    void *user_data = s_sheet.user_data;
    if (s_sheet.several[at >> 16]) {
        os_chip_set(chip, !chip_on(chip));
    } else if (s_sheet.stays) {
        for (int i = 0; i < (int)lv_obj_get_child_count(row); i++) {
            os_chip_set(lv_obj_get_child(row, i), lv_obj_get_child(row, i) == chip);
        }
    } else {
        os_modal_close();
    }
    cb((int)(at >> 16), (int)(at & 0xffff), user_data);
}

static void close_cb(lv_event_t *e)
{
    (void)e;
    os_modal_close();
}

static lv_obj_t *text(lv_obj_t *parent, const char *s, const lv_font_t *font, uint32_t colour)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, s);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, lv_color_hex(colour), LV_PART_MAIN);
    return l;
}

void os_choice_open(os_choice_kind_t kind, const os_choice_group_t *groups, int count, uint32_t accent,
    const char *note, os_choice_cb_t cb, void *user_data)
{
    count = count > OS_CHOICE_GROUPS ? OS_CHOICE_GROUPS : count;
    lv_obj_t *card = os_modal_open(OS_MODAL_SHEET);
    s_sheet.cb = cb;
    s_sheet.user_data = user_data;
    s_sheet.stays = count > 1;
    for (int g = 0; g < count; g++) {
        s_sheet.several[g] = groups[g].several;
        s_sheet.stays = s_sheet.stays || groups[g].several;
    }
    text(card, T(kind == OS_CHOICE_FILTER ? T_FILTER : T_SORT), &aether_font_32, OS_C_TEXT);
    for (int g = 0; g < count; g++) {
        if (groups[g].heading) {
            text(card, groups[g].heading, &aether_font_20, OS_C_DIM);
        }
        lv_obj_t *row = os_chips(card);
        for (int i = 0; i < groups[g].count; i++) {
            char s[96];
            if (groups[g].counts) {
                snprintf(s, sizeof s, "%s · %d", groups[g].names[i], groups[g].counts[i]);
            } else {
                snprintf(s, sizeof s, "%s", groups[g].names[i]);
            }
            os_chip(row, s, groups[g].several ? groups[g].chosen >> i & 1 : i == groups[g].chosen, accent,
                answer_cb, (void *)(((uintptr_t)g << 16) | (uintptr_t)i));
        }
    }
    if (note) {
        text(card, note, &aether_font_20, OS_C_DIM);
    }
    if (s_sheet.stays) {
        lv_obj_t *b = lv_button_create(card);
        lv_obj_set_size(b, LV_PCT(100), OS_TOUCH_FLOOR);
        lv_obj_set_style_radius(b, 12, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
        lv_obj_set_style_bg_color(b, lv_color_hex(OS_C_BTN), LV_PART_MAIN);
        lv_obj_add_event_cb(b, close_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, T(T_CLOSE));
        lv_obj_set_style_text_font(l, &aether_font_26, LV_PART_MAIN);
        lv_obj_set_style_text_color(l, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
        lv_obj_center(l);
    }
}
