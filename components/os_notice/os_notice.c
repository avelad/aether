#include "os_notice.h"

#include "aether_font.h"
#include "aether_icons.h"
#include "os_box.h"
#include "os_button.h"
#include "os_i18n.h"
#include "os_label.h"
#include "os_metrics.h"
#include "os_palette.h"

#include "os_notice_i18n_T.inc"

#define RADIUS 16

static const char *T(int id)
{
    return T_STR[os_i18n_lang()][id];
}

lv_obj_t *os_notice(lv_obj_t *parent, os_notice_t kind, const char *text)
{
    static const uint32_t GROUND[] = {OS_C_CARD, OS_C_GOOD_DIM, OS_C_WARN_DIM, OS_C_BAD_DIM};
    static const uint32_t INK[] = {OS_C_TEXT, OS_C_GOOD, OS_C_WARN, OS_C_BAD};
    lv_obj_t *box = os_box_fill(parent, GROUND[kind], RADIUS);
    lv_obj_set_size(box, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(box, OS_TOUCH_GAP, LV_PART_MAIN);
    return os_label_wrap(box, text, &aether_font_20, INK[kind]);
}

static void centred(lv_obj_t *label)
{
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
}

lv_obj_t *os_wifi_busy_page(
    lv_obj_t *parent, const char *why, uint32_t accent, lv_event_cb_t clicked, void *user_data)
{
    lv_obj_t *page = os_scroller(parent, OS_TOUCH_GAP);
    lv_obj_set_flex_align(page, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    os_label(page, AETHER_SYM_WIFI, &aether_icons_40, OS_C_DIM);
    centred(os_label_wrap(page, T(T_WIFI_BUSY), &aether_font_32, OS_C_TEXT));
    centred(os_label_wrap(page, why, &aether_font_26, OS_C_DIM));
    os_button_main(page, T(T_WIFI_TURN_OFF), accent, clicked, user_data);
    return page;
}

lv_obj_t *os_wifi_busy_notice(
    lv_obj_t *parent, const char *why, uint32_t accent, lv_event_cb_t clicked, void *user_data)
{
    lv_obj_t *card = os_card(parent);
    lv_obj_set_style_pad_all(card, OS_TOUCH_GAP, LV_PART_MAIN);
    os_label_wrap(card, T(T_WIFI_BUSY), &aether_font_26, OS_C_WARN);
    lv_obj_set_style_pad_bottom(os_label_wrap(card, why, &aether_font_20, OS_C_DIM), 8, LV_PART_MAIN);
    os_button_main(card, T(T_WIFI_TURN_OFF), accent, clicked, user_data);
    return card;
}
