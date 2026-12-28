/* Personal settings share geometry while retaining their controls on rotation. */
#include "settings_internal.h"
#include "aether_font.h"
#include "aether_icons.h"
#include "app_launcher.h"
#include "os_input.h"
#include "os_lock.h"
#include "os_metrics.h"
#include "os_modal.h"
#include "os_palette.h"
#include "os_ui.h"
#include "svc_gnss.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "app_settings_i18n_P.inc"

static const char *P(int id)
{
    const char *s = P_STR[os_i18n_lang()][id];
    return s ? s : P_STR[OS_LANG_EN][id];
}

typedef enum {
    PERSONAL_HOME,
    PERSONAL_LOCK,
    PERSONAL_GNSS
} personal_kind_t;
typedef enum {
    MODAL_REMOVE,
    MODAL_RESTART,
    MODAL_FACTORY
} personal_modal_t;
typedef struct {
    lv_obj_t *root, *columns, *group[2], *card[2], *form_head;
    lv_obj_t *toast, *error, *status, *note, *save, *remove, *pin[2], *field[2];
    lv_obj_t *swatch[6], *sw, *restart;
    lv_obj_t *modal, *modal_list, *modal_actions, *modal_pin, *modal_error;
    lv_obj_t *mode_check[4];
    lv_timer_t *toast_timer, *tick;
    personal_kind_t kind;
    personal_modal_t modal_kind;
    int mode;
    bool ready;
} personal_t;

static const uint32_t SWATCHES[] = {0x0e1116, OS_C_CARD, 0x14243a, 0x1a1030, 0x0d1f1a, 0x2a1420};
static const int COLOR_NAMES[] = {
    P_COLOR_GRAPHITE, P_COLOR_SLATE, P_COLOR_BLUE, P_COLOR_PURPLE, P_COLOR_GREEN, P_COLOR_RED};
static bool wide(void)
{
    return lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
}

static lv_obj_t *plain(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(o, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_clickable(o, false);
    lv_obj_set_scrollable(o, false);
    return o;
}

static lv_obj_t *text(lv_obj_t *parent, const char *value, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, value);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_obj_set_clickable(l, false);
    return l;
}

static lv_obj_t *body(lv_obj_t *parent, const char *value)
{
    return text(parent, value, &aether_font_26, OS_C_DIM);
}

static lv_obj_t *action(
    lv_obj_t *parent, const char *value, bool primary, lv_event_cb_t callback, personal_t *s)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, LV_PCT(100), primary ? OS_TOUCH_COMFY : OS_ROW_MIN);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_pad_hor(b, 24, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(primary ? OS_C_LINK : OS_C_BTN), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(OS_C_BTN), LV_STATE_DISABLED);
    lv_obj_set_style_color_filter_opa(b, LV_OPA_TRANSP, LV_STATE_DISABLED);
    lv_obj_t *l = text(b, value, &aether_font_26, primary ? 0x06111e : OS_C_TEXT);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, callback, LV_EVENT_CLICKED, s);
    return b;
}

static lv_obj_t *card(lv_obj_t *parent)
{
    lv_obj_t *c = plain(parent);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(c, lv_color_hex(os_ui_panel_amoled() ? 0x0e161e : 0x101820), 0);
    lv_obj_set_style_radius(c, 16, 0);
    lv_obj_set_style_pad_all(c, 24, 0);
    lv_obj_set_style_pad_row(c, 24, 0);
    return c;
}

static void error_set(lv_obj_t *l, const char *value)
{
    if (value) {
        lv_label_set_text(l, value);
    }
    lv_obj_set_hidden(l, value == NULL);
}

static void toast_expired(lv_timer_t *t)
{
    personal_t *s = lv_timer_get_user_data(t);
    s->toast_timer = NULL;
    lv_obj_set_hidden(s->toast, true);
}

static void toast(personal_t *s, const char *value)
{
    if (!s->toast) {
        s->toast = plain(s->root);
        lv_obj_set_floating(s->toast, true);
        lv_obj_set_style_bg_opa(s->toast, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(s->toast, lv_color_hex(OS_C_BTN), 0);
        lv_obj_set_style_radius(s->toast, 16, 0);
        lv_obj_set_style_pad_all(s->toast, 24, 0);
        lv_obj_set_style_min_height(s->toast, OS_ROW_MIN, 0);
        text(s->toast, value, &aether_font_26, OS_C_TEXT);
    } else {
        lv_label_set_text(lv_obj_get_child(s->toast, 0), value);
    }
    lv_obj_set_hidden(s->toast, false);
    lv_obj_set_width(s->toast, LV_MIN(480, lv_obj_get_content_width(s->root)));
    lv_obj_align(s->toast, LV_ALIGN_BOTTOM_MID, 0, -16);
    lv_obj_move_foreground(s->toast);
    if (s->toast_timer) {
        lv_timer_reset(s->toast_timer);
    } else {
        s->toast_timer = lv_timer_create(toast_expired, 3000, s);
        lv_timer_set_repeat_count(s->toast_timer, 1);
    }
}

static void modal_layout(personal_t *s)
{
    if (!s->modal || !s->modal_actions) {
        return;
    }
    lv_obj_set_style_pad_all(s->modal, 24, 0);
    lv_obj_set_style_pad_row(s->modal, 16, 0);
    if (s->modal_kind == MODAL_RESTART) {
        lv_obj_set_height(s->modal, LV_MIN(960, lv_display_get_vertical_resolution(NULL) - 64));
        lv_obj_set_scrollable(s->modal, false);
    }
    lv_obj_set_flex_flow(s->modal_actions, wide() ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    for (uint32_t i = 0; i < lv_obj_get_child_count(s->modal_actions); ++i) {
        lv_obj_t *b = lv_obj_get_child(s->modal_actions, i);
        lv_obj_set_width(b, wide() ? 0 : LV_PCT(100));
        lv_obj_set_flex_grow(b, wide() ? 1 : 0);
        lv_obj_set_height(b, OS_TOUCH_COMFY);
    }
}

static void layout(personal_t *s)
{
    if (!s->ready) {
        return;
    }
    int32_t width = lv_obj_get_content_width(s->root);
    if (width <= 0) {
        return;
    }
    bool w = wide();
    lv_obj_set_flex_flow(s->columns, w ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_gap(s->columns, w ? 24 : 48, 0);
    for (int i = 0; i < 2; ++i) {
        lv_obj_set_width(s->group[i], w ? (width - 24) / 2 : width);
        if (s->card[i]) {
            lv_obj_set_style_pad_all(s->card[i], w ? 16 : 24, 0);
        }
    }
    if (s->kind == PERSONAL_LOCK) {
        lv_obj_set_hidden(s->form_head, w);
        for (int i = 0; i < 2; ++i) {
            lv_obj_t *label = lv_obj_get_child(s->field[i], 0);
            lv_obj_set_flex_flow(s->field[i], w ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
            lv_obj_set_height(s->field[i], w ? OS_ROW_MIN : LV_SIZE_CONTENT);
            lv_obj_set_style_pad_gap(s->field[i], w ? 16 : 8, 0);
            lv_obj_set_width(label, w ? 0 : LV_PCT(100));
            lv_obj_set_flex_grow(label, w ? 1 : 0);
            lv_obj_set_width(s->pin[i], w ? 0 : LV_PCT(100));
            lv_obj_set_flex_grow(s->pin[i], w ? 1 : 0);
        }
        lv_obj_set_style_pad_row(s->card[1], w ? 16 : 24, 0);
    }
    if (s->toast) {
        lv_obj_set_width(s->toast, LV_MIN(480, width));
        lv_obj_align(s->toast, LV_ALIGN_BOTTOM_MID, 0, -16);
    }
    modal_layout(s);
}

static void resized(lv_event_t *e)
{
    layout(lv_event_get_user_data(e));
}
static void modal_resized(lv_event_t *e)
{
    modal_layout(lv_event_get_user_data(e));
}
static void modal_gone(lv_event_t *e)
{
    personal_t *s = lv_event_get_user_data(e);
    s->modal = s->modal_pin = s->modal_error = NULL;
}
static void gone(lv_event_t *e)
{
    personal_t *s = lv_event_get_user_data(e);
    lv_obj_remove_event_cb(s->root, resized);
    if (s->toast_timer) {
        lv_timer_delete(s->toast_timer);
    }
    if (s->tick) {
        lv_timer_delete(s->tick);
    }
    if (s->modal) {
        os_modal_close();
    }
    free(s);
}

static personal_t *create(lv_obj_t *root, const char *title, personal_kind_t kind)
{
    personal_t *s = calloc(1, sizeof *s);
    if (!s) {
        return NULL;
    }
    s->root = root;
    s->kind = kind;
    lv_obj_set_style_pad_hor(root, 32, 0);
    lv_obj_set_style_pad_top(root, 24, 0);
    lv_obj_set_style_pad_bottom(root, 32, 0);
    lv_obj_set_style_pad_row(root, 24, 0);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scrollable(root, true);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);
    text(root, title, &aether_font_32, OS_C_TEXT);
    s->columns = plain(root);
    for (int i = 0; i < 2; ++i) {
        s->group[i] = plain(s->columns);
        lv_obj_set_style_pad_row(s->group[i], 16, 0);
    }
    lv_obj_add_event_cb(root, gone, LV_EVENT_DELETE, s);
    lv_obj_add_event_cb(root, resized, LV_EVENT_SIZE_CHANGED, s);
    return s;
}

static void home_paint(personal_t *s)
{
    for (int i = 0; i < 6; ++i) {
        bool selected = SWATCHES[i] == app_launcher_bg();
        lv_obj_t *dot = lv_obj_get_child(s->swatch[i], 0);
        lv_obj_set_style_bg_opa(s->swatch[i], selected ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_outline_width(dot, selected ? 3 : 0, 0);
        lv_obj_set_hidden(lv_obj_get_child(dot, 0), !selected);
    }
}
static void swatch_clicked(lv_event_t *e)
{
    personal_t *s = lv_event_get_user_data(e);
    lv_obj_t *target = lv_event_get_current_target(e);
    for (int i = 0; i < 6; ++i) {
        if (target == s->swatch[i]) {
            bool ok = app_launcher_set_bg(SWATCHES[i]);
            error_set(s->error, ok ? NULL : P(P_SAVE_ERROR));
            home_paint(s);
            break;
        }
    }
}
static void reset_clicked(lv_event_t *e)
{
    personal_t *s = lv_event_get_user_data(e);
    bool ok = app_launcher_reset_order();
    error_set(s->error, ok ? NULL : P(P_SAVE_ERROR));
    if (ok) {
        toast(s, P(P_ORDER_RESET));
    }
}
void settings_home_create(lv_obj_t *root, const char *title)
{
    personal_t *s = create(root, title, PERSONAL_HOME);
    if (!s) {
        return;
    }
    text(s->group[0], P(P_BACKGROUND), &aether_font_20, OS_C_DIM);
    s->card[0] = card(s->group[0]);
    lv_obj_t *grid = plain(s->card[0]);
    static const int32_t cols[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
    static const int32_t rows[] = {112, 112, LV_GRID_TEMPLATE_LAST};
    lv_obj_set_grid_dsc_array(grid, cols, rows);
    lv_obj_set_style_pad_gap(grid, 16, 0);
    for (int i = 0; i < 6; ++i) {
        lv_obj_t *b = plain(grid);
        s->swatch[i] = b;
        lv_obj_set_grid_cell(b, LV_GRID_ALIGN_STRETCH, i % 3, 1, LV_GRID_ALIGN_STRETCH, i / 3, 1);
        lv_obj_set_style_pad_all(b, 8, 0);
        lv_obj_set_style_pad_row(b, 8, 0);
        lv_obj_set_style_radius(b, 12, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(OS_C_BTN), 0);
        lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_clickable(b, true);
        lv_obj_add_event_cb(b, swatch_clicked, LV_EVENT_CLICKED, s);
        lv_obj_t *dot = plain(b);
        lv_obj_set_size(dot, 56, 56);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(dot, lv_color_hex(SWATCHES[i]), 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(dot, 1, 0);
        lv_obj_set_style_border_color(dot, lv_color_hex(OS_C_FAINT), 0);
        lv_obj_set_style_outline_color(dot, lv_color_hex(OS_C_LINK), 0);
        lv_obj_set_style_outline_pad(dot, 3, 0);
        lv_obj_t *check = text(dot, LV_SYMBOL_OK, &aether_font_26, OS_C_WHITE);
        lv_obj_set_style_text_align(check, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_flex_align(dot, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_t *name = text(b, P(COLOR_NAMES[i]), &aether_font_20, OS_C_TEXT);
        lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);
    }
    text(s->group[1], P(P_ORDER), &aether_font_20, OS_C_DIM);
    s->card[1] = card(s->group[1]);
    body(s->card[1], P(P_ORDER_NOTE));
    action(s->card[1], P(P_RESET_ORDER), false, reset_clicked, s);
    s->error = text(s->group[1], "", &aether_font_26, OS_C_BAD);
    error_set(s->error, NULL);
    home_paint(s);
    s->ready = true;
    layout(s);
}

static void lock_refresh(personal_t *s)
{
    bool has = os_lock_has_pin();
    lv_label_set_text(s->status, P(has ? P_PIN_SET : P_PIN_NONE));
    lv_label_set_text(s->note, P(has ? P_PIN_SET_NOTE : P_PIN_NONE_NOTE));
    lv_label_set_text(s->form_head, P(has ? P_PIN_CHANGE : P_PIN_CONFIGURE));
    lv_obj_set_hidden(s->remove, !has);
}
static bool six_digits(const char *pin)
{
    return strlen(pin) == 6 && strspn(pin, "0123456789") == 6;
}
static void save_ready(personal_t *s, bool ready)
{
    if (ready) {
        lv_obj_remove_state(s->save, LV_STATE_DISABLED);
    } else {
        lv_obj_add_state(s->save, LV_STATE_DISABLED);
    }
    lv_obj_set_style_text_color(lv_obj_get_child(s->save, 0), lv_color_hex(ready ? 0x06111e : OS_C_DIM), 0);
}
static void pin_edited(lv_event_t *e)
{
    personal_t *s = lv_event_get_user_data(e);
    bool ready = six_digits(lv_textarea_get_text(s->pin[0])) && six_digits(lv_textarea_get_text(s->pin[1]));
    save_ready(s, ready);
    error_set(s->error, NULL);
}
static void pin_saved(lv_event_t *e)
{
    personal_t *s = lv_event_get_user_data(e);
    const char *a = lv_textarea_get_text(s->pin[0]);
    const char *b = lv_textarea_get_text(s->pin[1]);
    if (!six_digits(a) || !six_digits(b)) {
        return;
    }
    if (strcmp(a, b) != 0) {
        error_set(s->error, P(P_PIN_MISMATCH));
        return;
    }
    if (!os_lock_set_pin(a)) {
        error_set(s->error, P(P_SAVE_ERROR));
        return;
    }
    os_input_hide();
    for (int i = 0; i < 2; ++i) {
        lv_textarea_set_text(s->pin[i], "");
    }
    save_ready(s, false);
    error_set(s->error, NULL);
    lock_refresh(s);
    toast(s, P(P_PIN_SAVED));
}
static void cancelled(lv_event_t *e)
{
    (void)e;
    os_modal_close();
}
static lv_obj_t *pin_input(lv_obj_t *parent)
{
    lv_obj_t *ta = lv_textarea_create(parent);
    lv_obj_set_size(ta, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_text_font(ta, &aether_font_26, 0);
    lv_obj_set_style_text_color(ta, lv_color_hex(OS_C_TEXT), 0);
    lv_obj_set_style_bg_color(ta, lv_color_hex(OS_C_BTN), 0);
    lv_obj_set_style_radius(ta, 12, 0);
    lv_obj_set_style_pad_all(ta, 16, 0);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_password_mode(ta, true);
    lv_textarea_set_accepted_chars(ta, "0123456789");
    lv_textarea_set_max_length(ta, 6);
    lv_textarea_set_placeholder_text(ta, P(P_PIN_SIX));
    os_input_bind_number(ta);
    lv_obj_set_height(ta, OS_ROW_MIN);
    return ta;
}
static void modal_begin(personal_t *s, personal_modal_t kind, const char *title)
{
    os_modal_close();
    s->modal_kind = kind;
    s->modal_list = s->modal_actions = NULL;
    s->modal = os_modal_open(OS_MODAL_CENTRE);
    text(s->modal, title, &aether_font_32, OS_C_TEXT);
    lv_obj_add_event_cb(s->modal, modal_gone, LV_EVENT_DELETE, s);
    lv_obj_add_event_cb(s->modal, modal_resized, LV_EVENT_SIZE_CHANGED, s);
}
static void remove_confirmed(lv_event_t *e)
{
    personal_t *s = lv_event_get_user_data(e);
    if (!os_lock_check_pin(lv_textarea_get_text(s->modal_pin))) {
        error_set(s->modal_error, P(P_PIN_WRONG));
        lv_textarea_set_text(s->modal_pin, "");
        return;
    }
    if (!os_lock_set_pin("")) {
        error_set(s->modal_error, P(P_SAVE_ERROR));
        return;
    }
    os_modal_close();
    lock_refresh(s);
    toast(s, P(P_PIN_REMOVED));
}
static void remove_clicked(lv_event_t *e)
{
    personal_t *s = lv_event_get_user_data(e);
    modal_begin(s, MODAL_REMOVE, P(P_PIN_REMOVE));
    body(s->modal, P(P_PIN_ENTER));
    text(s->modal, P(P_PIN_CURRENT), &aether_font_26, OS_C_TEXT);
    s->modal_pin = pin_input(s->modal);
    s->modal_error = text(s->modal, "", &aether_font_26, OS_C_BAD);
    error_set(s->modal_error, NULL);
    s->modal_actions = plain(s->modal);
    lv_obj_set_style_pad_gap(s->modal_actions, 16, 0);
    action(s->modal_actions, P(P_CANCEL), false, cancelled, s);
    lv_obj_t *del = action(s->modal_actions, P(P_PIN_REMOVE), false, remove_confirmed, s);
    lv_obj_set_style_text_color(lv_obj_get_child(del, 0), lv_color_hex(OS_C_BAD), 0);
    modal_layout(s);
}
void settings_lock_create(lv_obj_t *root, const char *title)
{
    personal_t *s = create(root, title, PERSONAL_LOCK);
    if (!s) {
        return;
    }
    text(s->group[0], P(P_PROTECTION), &aether_font_20, OS_C_DIM);
    s->card[0] = card(s->group[0]);
    lv_obj_t *row = settings_row(s->card[0], P(P_PIN));
    lv_obj_set_clickable(row, false);
    s->status = text(row, "", &aether_font_20, OS_C_DIM);
    lv_obj_set_width(s->status, LV_SIZE_CONTENT);
    s->note = body(s->group[0], "");
    s->remove = action(s->group[0], P(P_PIN_REMOVE), false, remove_clicked, s);
    lv_obj_set_style_text_color(lv_obj_get_child(s->remove, 0), lv_color_hex(OS_C_BAD), 0);
    s->form_head = text(s->group[1], "", &aether_font_20, OS_C_DIM);
    s->card[1] = card(s->group[1]);
    for (int i = 0; i < 2; ++i) {
        s->field[i] = plain(s->card[1]);
        lv_obj_set_flex_align(s->field[i], LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        text(s->field[i], P(i ? P_PIN_REPEAT : P_PIN_NEW), &aether_font_26, OS_C_TEXT);
        s->pin[i] = pin_input(s->field[i]);
        lv_obj_add_event_cb(s->pin[i], pin_edited, LV_EVENT_VALUE_CHANGED, s);
    }
    s->error = text(s->card[1], "", &aether_font_26, OS_C_BAD);
    error_set(s->error, NULL);
    s->save = action(s->card[1], P(P_PIN_SAVE), true, pin_saved, s);
    save_ready(s, false);
    lock_refresh(s);
    s->ready = true;
    layout(s);
}

static void gnss_refresh(lv_timer_t *timer)
{
    personal_t *s = lv_timer_get_user_data(timer);
    bool enabled = svc_gnss_enabled();
    if (enabled) {
        lv_obj_add_state(s->sw, LV_STATE_CHECKED);
        lv_obj_remove_state(s->restart, LV_STATE_DISABLED);
    } else {
        lv_obj_remove_state(s->sw, LV_STATE_CHECKED);
        lv_obj_add_state(s->restart, LV_STATE_DISABLED);
    }
    gnss_state_t st;
    svc_gnss_state(&st);
    char value[96];
    if (!enabled) {
        snprintf(value, sizeof value, "%s", P(P_GPS_OFF));
    } else if (!svc_gnss_running()) {
        snprintf(value, sizeof value, "%s", P(P_GPS_IDLE));
    } else if (!svc_gnss_recent_fix(5000)) {
        snprintf(value, sizeof value, "%s", P(P_GPS_SEARCH));
    } else {
        snprintf(value, sizeof value, "%s · %d/%d", st.fix == GNSS_FIX_3D ? "3D" : "2D", st.sats_used,
            st.sats_in_view);
    }
    if (strcmp(value, lv_label_get_text(s->status)) != 0) {
        lv_label_set_text(s->status, value);
    }
}
static void gps_changed(lv_event_t *e)
{
    personal_t *s = lv_event_get_user_data(e);
    svc_gnss_set_enabled(lv_obj_has_state(s->sw, LV_STATE_CHECKED));
    gnss_refresh(s->tick);
}
static void gps_row_clicked(lv_event_t *e)
{
    personal_t *s = lv_event_get_user_data(e);
    svc_gnss_set_enabled(!svc_gnss_enabled());
    gnss_refresh(s->tick);
}
static void mode_chosen(lv_event_t *e)
{
    personal_t *s = lv_event_get_user_data(e);
    s->mode = (int)(intptr_t)lv_obj_get_user_data(lv_event_get_current_target(e));
    for (int i = 0; i < 4; ++i) {
        if (i == s->mode) {
            lv_obj_add_state(s->mode_check[i], LV_STATE_CHECKED);
        } else {
            lv_obj_remove_state(s->mode_check[i], LV_STATE_CHECKED);
        }
    }
}
static void factory_confirmed(lv_event_t *e)
{
    personal_t *s = lv_event_get_user_data(e);
    os_modal_close();
    if (!svc_gnss_enabled()) {
        return;
    }
    svc_gnss_restart(3);
    toast(s, P(P_RESTART_SENT));
}
static void restart_confirmed(lv_event_t *e)
{
    personal_t *s = lv_event_get_user_data(e);
    int mode = s->mode;
    os_modal_close();
    if (!svc_gnss_enabled()) {
        return;
    }
    if (mode == 3) {
        modal_begin(s, MODAL_FACTORY, P(P_FACTORY_TITLE));
        body(s->modal, P(P_FACTORY_WARN));
        s->modal_actions = plain(s->modal);
        lv_obj_set_style_pad_gap(s->modal_actions, 16, 0);
        action(s->modal_actions, P(P_CANCEL), false, cancelled, s);
        lv_obj_t *b = action(s->modal_actions, P(P_RESET), false, factory_confirmed, s);
        lv_obj_set_style_text_color(lv_obj_get_child(b, 0), lv_color_hex(OS_C_BAD), 0);
        modal_layout(s);
    } else {
        svc_gnss_restart(mode);
        toast(s, P(P_RESTART_SENT));
    }
}
static void restart_clicked(lv_event_t *e)
{
    personal_t *s = lv_event_get_user_data(e);
    if (!svc_gnss_enabled()) {
        return;
    }
    s->mode = 0;
    modal_begin(s, MODAL_RESTART, P(P_RESTART_TITLE));
    body(s->modal, P(P_RESTART_NOTE));
    s->modal_list = plain(s->modal);
    lv_obj_set_height(s->modal_list, 0);
    lv_obj_set_flex_grow(s->modal_list, 1);
    lv_obj_set_scrollable(s->modal_list, true);
    lv_obj_set_scroll_dir(s->modal_list, LV_DIR_VER);
    static const int names[] = {P_HOT, P_WARM, P_COLD, P_FACTORY};
    static const int hints[] = {P_HOT_NOTE, P_WARM_NOTE, P_COLD_NOTE, P_FACTORY_NOTE};
    for (int i = 0; i < 4; ++i) {
        lv_obj_t *row = plain(s->modal_list);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(row, 16, 0);
        lv_obj_set_style_pad_ver(row, 16, 0);
        lv_obj_set_style_min_height(row, OS_TOUCH_COMFY, 0);
        lv_obj_set_clickable(row, true);
        lv_obj_set_user_data(row, (void *)(intptr_t)i);
        lv_obj_add_event_cb(row, mode_chosen, LV_EVENT_CLICKED, s);
        lv_obj_t *cb = lv_checkbox_create(row);
        s->mode_check[i] = cb;
        lv_checkbox_set_text(cb, "");
        lv_obj_set_style_text_font(cb, &aether_font_26, 0);
        lv_obj_set_style_radius(cb, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
        lv_obj_set_clickable(cb, false);
        if (!i) {
            lv_obj_add_state(cb, LV_STATE_CHECKED);
        }
        lv_obj_t *copy = plain(row);
        lv_obj_set_width(copy, 0);
        lv_obj_set_flex_grow(copy, 1);
        lv_obj_set_style_pad_row(copy, 8, 0);
        text(copy, P(names[i]), &aether_font_26, OS_C_TEXT);
        body(copy, P(hints[i]));
    }
    s->modal_actions = plain(s->modal);
    lv_obj_set_style_pad_gap(s->modal_actions, 16, 0);
    action(s->modal_actions, P(P_CANCEL), false, cancelled, s);
    action(s->modal_actions, P(P_RESTART), true, restart_confirmed, s);
    modal_layout(s);
}
void settings_gnss_create(lv_obj_t *root, const char *title)
{
    personal_t *s = create(root, title, PERSONAL_GNSS);
    if (!s) {
        return;
    }
    text(s->group[0], P(P_POSITION), &aether_font_20, OS_C_DIM);
    s->card[0] = card(s->group[0]);
    lv_obj_set_style_pad_row(s->card[0], 0, 0);
    lv_obj_t *row = settings_row(s->card[0], P(P_GPS));
    s->sw = lv_switch_create(row);
    lv_obj_set_size(s->sw, 52, 30);
    os_touch_reach(s->sw, 52, 30);
    lv_obj_add_event_cb(s->sw, gps_changed, LV_EVENT_VALUE_CHANGED, s);
    lv_obj_add_event_cb(row, gps_row_clicked, LV_EVENT_CLICKED, s);
    row = settings_row(s->card[0], P(P_RECEIVER));
    lv_obj_set_clickable(row, false);
    s->status = text(row, "", &aether_font_20, OS_C_DIM);
    lv_obj_set_width(s->status, 0);
    lv_obj_set_flex_grow(s->status, 1);
    lv_obj_set_style_text_align(s->status, LV_TEXT_ALIGN_RIGHT, 0);
    body(s->group[0], P(P_GPS_NOTE));
    text(s->group[1], P(P_DIAGNOSTICS), &aether_font_20, OS_C_DIM);
    s->card[1] = card(s->group[1]);
    s->restart = settings_row(s->card[1], P(P_RESTART_TITLE));
    lv_obj_t *label = lv_obj_get_child(s->restart, 0);
    lv_obj_set_width(label, 0);
    lv_obj_set_flex_grow(label, 1);
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_t *arrow = lv_label_create(s->restart);
    lv_label_set_text(arrow, LV_SYMBOL_RIGHT);
    lv_obj_set_style_text_font(arrow, &aether_font_26, 0);
    lv_obj_add_event_cb(s->restart, restart_clicked, LV_EVENT_CLICKED, s);
    body(s->group[1], P(P_DIAG_NOTE));
    s->tick = lv_timer_create(gnss_refresh, 400, s);
    gnss_refresh(s->tick);
    s->ready = true;
    layout(s);
}
