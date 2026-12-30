#include "os_box.h"
#include "os_button.h"
#include "os_confirm.h"

#include "aether_font.h"
#include "os_i18n.h"
#include "os_label.h"
#include "os_metrics.h"
#include "os_modal.h"
#include "os_palette.h"
#include "os_words.h"

#include "os_confirm_i18n_T.inc"

/* One modal at a time, so one answer. */
static void (*s_yes)(void *arg);
static void *s_arg;

static const char *T(int id)
{
    if (id >= OS_W_FIRST) {
        return os_word(id);
    }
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
    os_label_wrap(card, str, font, color);
}

static lv_obj_t *actions(lv_obj_t *card)
{
    lv_obj_t *row = os_row(card, OS_TOUCH_GAP);
    lv_obj_set_style_pad_top(row, 8, LV_PART_MAIN);
    return row;
}

void os_confirm(const os_confirm_t *q)
{
    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
    lv_obj_set_style_pad_row(card, 16, LV_PART_MAIN);
    const bool discard = q->verb == OS_CONFIRM_DISCARD;
    words(card, discard && !q->question ? T(T_LEAVE) : q->question, &aether_font_32, OS_C_TEXT);
    words(card, q->name, &aether_font_26, OS_C_TEXT);
    words(card, q->detail ? q->detail : T(discard ? T_LOST : T_FOR_GOOD), &aether_font_20, OS_C_DIM);

    lv_obj_t *row = actions(card);
    s_yes = q->yes;
    s_arg = q->arg;
    os_button(row, T(discard ? T_KEEP : OS_W_CANCEL), no_cb, NULL);
    static const int VERB[] = {OS_W_DELETE, T_REMOVE, T_FORGET, T_CLEAR, T_DISCARD, T_FORMAT};
    os_button_danger(row, T(VERB[q->verb]), yes_cb, NULL);
}

void os_confirm_failed(const char *title, const char *detail)
{
    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
    lv_obj_set_style_pad_row(card, 16, LV_PART_MAIN);
    words(card, title, &aether_font_32, OS_C_TEXT);
    words(card, detail, &aether_font_20, OS_C_DIM);
    os_button(actions(card), os_word(OS_W_CLOSE), no_cb, NULL);
}
