#include "os_input.h"

#include "os_i18n.h"

#define KB_H 420

static lv_obj_t *s_keyboard;
static lv_obj_t *s_accent_bar;

/* Per-language accent keys inserted into the focused textarea. The default UI
 * font (os_ui) carries the Latin-1 range so these render. */
static const char *ACC_ES[] = {"ñ", "á", "é", "í", "ó", "ú", "ü"};
static const char *ACC_FR[] = {"à", "â", "ç", "é", "è", "ê", "î", "ô"};
static const char *ACC_DE[] = {"ä", "ö", "ü", "ß"};
static const char *ACC_IT[] = {"à", "è", "é", "ì", "ò", "ù"};
static const char *ACC_PT[] = {"ã", "á", "â", "ç", "é", "ê", "õ", "ó"};

static const char *const *accents_for(os_lang_t lang, int *count)
{
    switch (lang) {
        case OS_LANG_ES: *count = 7; return ACC_ES;
        case OS_LANG_FR: *count = 8; return ACC_FR;
        case OS_LANG_DE: *count = 4; return ACC_DE;
        case OS_LANG_IT: *count = 6; return ACC_IT;
        case OS_LANG_PT: *count = 8; return ACC_PT;
        default:         *count = 0; return NULL;
    }
}

static void show_kb(bool show)
{
    if (show) {
        lv_obj_remove_flag(s_keyboard, LV_OBJ_FLAG_HIDDEN);
        if (s_accent_bar) lv_obj_remove_flag(s_accent_bar, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_keyboard, LV_OBJ_FLAG_HIDDEN);
        if (s_accent_bar) lv_obj_add_flag(s_accent_bar, LV_OBJ_FLAG_HIDDEN);
    }
}

static void accent_cb(lv_event_t *e)
{
    const char *ch = (const char *)lv_event_get_user_data(e);
    lv_obj_t *ta = lv_keyboard_get_textarea(s_keyboard);
    if (ta != NULL) lv_textarea_add_text(ta, ch);
}

static void keyboard_event(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_READY || code == LV_EVENT_CANCEL) show_kb(false);
}

static void textarea_event(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_obj_t *ta = lv_event_get_target(e);
    if (code == LV_EVENT_FOCUSED) {
        lv_keyboard_set_textarea(s_keyboard, ta);
        show_kb(true);
    } else if (code == LV_EVENT_DEFOCUSED) {
        show_kb(false);
    }
}

void os_input_init(void)
{
    if (s_keyboard != NULL) return;

    s_keyboard = lv_keyboard_create(lv_layer_top());
    lv_obj_set_size(s_keyboard, LV_PCT(100), KB_H);
    lv_obj_align(s_keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_add_flag(s_keyboard, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(s_keyboard, keyboard_event, LV_EVENT_ALL, NULL);

    int n;
    const char *const *acc = accents_for(os_i18n_lang(), &n);
    if (n <= 0) return;

    s_accent_bar = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_accent_bar, LV_PCT(100), 44);
    lv_obj_align(s_accent_bar, LV_ALIGN_BOTTOM_MID, 0, -KB_H);
    lv_obj_set_style_bg_color(s_accent_bar, lv_color_hex(0x1c1f26), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_accent_bar, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_accent_bar, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_accent_bar, 4, LV_PART_MAIN);
    lv_obj_set_style_pad_column(s_accent_bar, 4, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_accent_bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_accent_bar, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(s_accent_bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s_accent_bar, LV_OBJ_FLAG_HIDDEN);

    for (int i = 0; i < n; i++) {
        lv_obj_t *b = lv_button_create(s_accent_bar);
        lv_obj_set_size(b, 36, 36);
        lv_obj_set_style_bg_color(b, lv_color_hex(0x30363d), LV_PART_MAIN);
        lv_obj_set_style_radius(b, 6, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(b, accent_cb, LV_EVENT_CLICKED, (void *)acc[i]);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, acc[i]);
        lv_obj_center(l);
    }
}

void os_input_bind(lv_obj_t *textarea)
{
    if (textarea == NULL) return;
    lv_obj_add_event_cb(textarea, textarea_event, LV_EVENT_ALL, NULL);
}
