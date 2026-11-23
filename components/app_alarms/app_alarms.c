/*
 * Alarms — the list and the editor, plus the screen that takes over when one
 * rings.
 *
 * The counting is not here. svc_alarms owns the schedule, the store and the
 * ringing, because "wake me at 06:45" only means anything if you can leave the
 * app — and apps are torn down when closed. This file edits records and draws
 * them.
 *
 * What the ringing screen SAYS is the exception, and it is why
 * app_alarms_register() must run at boot rather than when the app opens: the
 * moment an alarm goes off the app is almost certainly not running. The screen
 * itself, the tone and the buzz are os_ring's, shared with the Timer; this file
 * only hands it the time, the label and the two buttons.
 */
#include "app_alarms.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "aether_font.h"
#include "aether_icons.h"
#include "os_core.h"
#include "os_i18n.h"
#include "os_input.h"
#include "os_list.h"
#include "os_modal.h"
#include "os_empty.h"
#include "os_ring.h"
#include "os_time.h"
#include "os_ui.h"
#include "svc_alarms.h"

#include "app_alarms_i18n_A.inc"

static const char *T(int id)
{
    const char *s = A_STR[os_i18n_lang()][id];
    return s ? s : A_STR[OS_LANG_EN][id];
}
static const char *alarms_name(void)
{
    return T(A_NAME);
}

/* --- weekday order ---
 * The mask numbers days with Sunday as bit 0 (matching struct tm). The UI shows
 * them starting wherever the region setting says the week begins, which
 * os_time_week_start() reports as 0 = Monday. These two conventions meet here
 * and nowhere else. */
static int slot_to_mask_bit(int slot)
{
    int mon0 = (os_time_week_start() + slot) % 7;   /* 0 = Monday */
    return (mon0 + 1) % 7;                          /* 0 = Sunday, as the mask */
}
static const char *slot_name(int slot)
{
    return os_time_weekday_short((os_time_week_start() + slot) % 7);
}

/* --- shared bits --- */

static lv_obj_t *s_root;
static lv_obj_t *s_list;
static int s_edit_index;    /* -1 while adding */
static alarm_t s_draft;

static void build_list(lv_obj_t *root);

static void fmt_time(const alarm_t *a, char *buf, size_t n)
{
    if (os_time_is_24h()) {
        snprintf(buf, n, "%02d:%02d", a->hour, a->minute);
    } else {
        int h = a->hour % 12;
        if (h == 0) {
            h = 12;
        }
        snprintf(buf, n, "%d:%02d %s", h, a->minute, a->hour < 12 ? "AM" : "PM");
    }
}

/* "Once" / "Every day" / "Mon Tue Wed" — the days in the user's week order. */
static void fmt_days(const alarm_t *a, char *buf, size_t n)
{
    if (a->days == 0) {
        strlcpy(buf, T(A_ONCE), n);
        return;
    }
    if ((a->days & ALARM_EVERY_DAY) == ALARM_EVERY_DAY) {
        strlcpy(buf, T(A_EVERY), n);
        return;
    }
    buf[0] = '\0';
    for (int s = 0; s < 7; s++) {
        if (!(a->days & (1u << slot_to_mask_bit(s)))) {
            continue;
        }
        if (buf[0]) {
            strlcat(buf, " ", n);
        }
        strlcat(buf, slot_name(s), n);
    }
}

/* --- what the ringing screen says ------------------------------------------
 *
 * os_ring draws it, keeps it in front of the lock screen, rings and buzzes;
 * these callbacks run on the LVGL task and only describe the alarm. */

static void ring_text(char *big, size_t big_n, char *sub, size_t sub_n)
{
    alarm_t a;
    if (!svc_alarms_get(svc_alarms_ringing_index(), &a)) {
        return;
    }
    fmt_time(&a, big, big_n);
    strlcpy(sub, a.label[0] ? a.label : T(A_ALARM), sub_n);
}

static const char *ring_snooze_label(void)
{
    static char buf[40];
    snprintf(buf, sizeof(buf), "%s %d min", T(A_SNOOZE), svc_alarms_snooze_minutes());
    return buf;
}
static const char *ring_dismiss_label(void)
{
    return T(A_DISMISS);
}

/* Both clear the ring through the service, which calls os_ring_clear(). */
static void ring_snooze(void)
{
    svc_alarms_snooze();
}
static void ring_dismiss(void)
{
    svc_alarms_dismiss();
}

static const os_ring_desc_t RING = {
    .icon = AETHER_SYM_BELL,
    .color = 0xf59f0b,
    .text = ring_text,
    .label = {ring_snooze_label, ring_dismiss_label},
    .action = {ring_snooze, ring_dismiss},
};

/* Called on the alarms task: os_ring_raise() is safe from there and takes no
 * UI lock, so no lv_async_call() is needed. */
static void on_ring(int index, bool vibrate)
{
    (void)index;
    os_ring_raise(OS_RING_ALARM, &RING, vibrate);
}

/* --- editor --- */

static lv_obj_t *s_editor_root, *s_hour_roller, *s_min_roller, *s_label_ta;
static lv_obj_t *s_label_root, *s_label_done;
static lv_obj_t *s_repeat_text, *s_label_text, *s_next_text;
static lv_obj_t *s_day_btn[7], *s_picker_day[7];
static lv_timer_t *s_editor_tick, *s_list_tick;
static bool s_editor_dirty, s_list_dirty, s_editor_wide, s_list_wide;
static bool s_rows_dirty;
static int s_next_index = -1, s_next_minute = -1;

static bool is_wide(void)
{
    return lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
}

static bool pointer_pressed(void)
{
    for (lv_indev_t *input = lv_indev_get_next(NULL); input; input = lv_indev_get_next(input)) {
        if (lv_indev_get_type(input) == LV_INDEV_TYPE_POINTER &&
            lv_indev_get_state(input) == LV_INDEV_STATE_PRESSED) {
            return true;
        }
    }
    return false;
}

static lv_obj_t *box(lv_obj_t *parent, lv_flex_flow_t flow)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(obj, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_gap(obj, 16, LV_PART_MAIN);
    lv_obj_set_flex_flow(obj, flow);
    lv_obj_set_scrollable(obj, false);
    lv_obj_set_clickable(obj, false);
    return obj;
}

static lv_obj_t *text(lv_obj_t *parent, const char *value, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, value);
    lv_obj_set_style_text_font(label, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, lv_color_hex(color), LV_PART_MAIN);
    return label;
}

static lv_obj_t *button(lv_obj_t *parent, const char *value, uint32_t bg, lv_event_cb_t cb, void *user)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_height(b, OS_ROW_MIN);
    lv_obj_set_style_pad_hor(b, 16, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(b, 16, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
    lv_obj_t *l = text(b, value, &aether_font_26, 0xffffff);
    lv_obj_center(l);
    return b;
}

static void root_style(lv_obj_t *root)
{
    lv_obj_set_style_bg_color(root, lv_color_hex(0x080f10), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_text_font(root, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(root, 32, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(root, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_gap(root, 16, LV_PART_MAIN);
    lv_obj_set_scrollable(root, false);
}

static void refresh_draft(void)
{
    if (s_repeat_text) {
        char days[64];
        fmt_days(&s_draft, days, sizeof(days));
        lv_label_set_text(s_repeat_text, days);
    }
    if (s_label_text) {
        lv_label_set_text(s_label_text, s_draft.label[0] ? s_draft.label : T(A_LABEL));
    }
    for (int i = 0; i < 7; i++) {
        bool on = (s_draft.days & (1u << slot_to_mask_bit(i))) != 0;
        lv_obj_t *controls[] = {s_day_btn[i], s_picker_day[i]};
        for (int j = 0; j < 2; j++) {
            if (controls[j]) {
                if (on) {
                    lv_obj_add_state(controls[j], LV_STATE_CHECKED);
                } else {
                    lv_obj_remove_state(controls[j], LV_STATE_CHECKED);
                }
            }
        }
    }
}

static void day_cb(lv_event_t *e)
{
    int slot = (int)(intptr_t)lv_event_get_user_data(e);
    s_draft.days ^= (uint8_t)(1u << slot_to_mask_bit(slot));
    refresh_draft();
}

static lv_obj_t *day_button(lv_obj_t *parent, int slot, int size)
{
    lv_obj_t *b = button(parent, slot_name(slot), 0x212a34, day_cb, (void *)(intptr_t)slot);
    lv_obj_set_size(b, size, size);
    lv_obj_set_style_pad_all(b, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x2477f0), LV_STATE_CHECKED);
    lv_obj_set_style_text_color(b, lv_color_hex(0xb0bec8), LV_PART_MAIN);
    /* The label inherits the checked colour from the button. */
    lv_obj_t *l = lv_obj_get_child(b, 0);
    lv_obj_remove_local_style_prop(l, LV_STYLE_TEXT_COLOR, LV_PART_MAIN);
    lv_obj_set_style_text_color(b, lv_color_hex(0xffffff), LV_STATE_CHECKED);
    return b;
}

static void modal_close_cb(lv_event_t *e)
{
    (void)e;
    os_modal_close();
}

static void picker_deleted(lv_event_t *e)
{
    (void)e;
    memset(s_picker_day, 0, sizeof(s_picker_day));
}

static void preset_cb(lv_event_t *e)
{
    s_draft.days = (uint8_t)(intptr_t)lv_event_get_user_data(e);
    refresh_draft();
}

static void repeat_cb(lv_event_t *e)
{
    (void)e;
    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
    lv_obj_set_style_text_font(card, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_pad_row(card, 16, LV_PART_MAIN);
    lv_obj_add_event_cb(card, picker_deleted, LV_EVENT_DELETE, NULL);
    text(card, T(A_REPEAT), &aether_font_32, 0xffffff);
    lv_obj_t *presets = box(card, LV_FLEX_FLOW_ROW);
    lv_obj_set_size(presets, LV_PCT(100), OS_ROW_MIN);
    const int keys[] = {A_ONCE, A_WEEKDAYS, A_ALL};
    const int masks[] = {0, ALARM_WEEKDAYS, ALARM_EVERY_DAY};
    for (int i = 0; i < 3; i++) {
        lv_obj_t *b = button(presets, T(keys[i]), 0x212a34, preset_cb, (void *)(intptr_t)masks[i]);
        lv_obj_set_width(b, 0);
        lv_obj_set_flex_grow(b, 1);
        lv_obj_set_style_pad_hor(b, 8, LV_PART_MAIN);
        lv_obj_set_style_text_font(lv_obj_get_child(b, 0), &aether_font_20, LV_PART_MAIN);
    }
    lv_obj_t *days = box(card, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_size(days, LV_PCT(100), LV_SIZE_CONTENT);
    for (int i = 0; i < 7; i++) {
        s_picker_day[i] = day_button(days, i, OS_ROW_MIN);
    }
    lv_obj_t *done = button(card, T(A_DONE), 0x2477f0, modal_close_cb, NULL);
    lv_obj_set_width(done, LV_PCT(100));
    /* Selection edits the alarm draft; the alarm's Save still owns persistence. */
    refresh_draft();
}

/* Snooze is a device preference, shared by every alarm. */
static void snooze_len_cb(lv_event_t *e)
{
    static const int values[] = {5, 9, 10, 15, 20, 30};
    uint32_t i = lv_dropdown_get_selected(lv_event_get_target(e));
    if (i < 6) {
        svc_alarms_set_snooze_minutes(values[i]);
    }
}

static void vibrate_cb(lv_event_t *e)
{
    s_draft.vibrate = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED);
}

static void time_cb(lv_event_t *e)
{
    lv_obj_t *r = lv_event_get_target(e);
    if (r == s_hour_roller) {
        s_draft.hour = (uint8_t)lv_roller_get_selected(r);
    } else {
        s_draft.minute = (uint8_t)lv_roller_get_selected(r);
    }
}

static void save_cb(lv_event_t *e)
{
    (void)e;
    s_draft.enabled = true;
    if (s_edit_index < 0) {
        svc_alarms_add(&s_draft);
    } else {
        svc_alarms_set(s_edit_index, &s_draft);
    }
    os_view_pop();
}

static void delete_confirm_cb(lv_event_t *e)
{
    (void)e;
    if (s_edit_index >= 0) {
        svc_alarms_remove(s_edit_index);
    }
    os_modal_close();
    os_view_pop();
}

static void delete_cb(lv_event_t *e)
{
    (void)e;
    lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
    lv_obj_set_style_text_font(card, &aether_font_26, LV_PART_MAIN);
    lv_obj_t *question = text(card, T(A_DELETE_QUESTION), &aether_font_32, 0xffffff);
    lv_obj_set_width(question, LV_PCT(100));
    lv_obj_t *del = button(card, T(A_DELETE), 0xbf353d, delete_confirm_cb, NULL);
    lv_obj_set_width(del, LV_PCT(100));
    lv_obj_t *cancel = button(card, T(A_CANCEL), 0x212a34, modal_close_cb, NULL);
    lv_obj_set_width(cancel, LV_PCT(100));
}

static void label_destroy(void)
{
    os_input_set_kb_cb(NULL);
    os_input_hide();
    s_label_ta = s_label_root = s_label_done = NULL;
    refresh_draft();
}

static void label_keyboard(int32_t height)
{
    if (!s_label_root) {
        return;
    }
    /* Keep the opaque page full-height instead of exposing a covered view in
     * the shared input viewport's reveal gap. Keyboard OK replaces the footer. */
    lv_obj_set_style_pad_bottom(s_label_root, height + 16, LV_PART_MAIN);
    if (s_label_done) {
        lv_obj_set_hidden(s_label_done, height > 0);
    }
}

static void label_cancel_cb(lv_event_t *e)
{
    (void)e;
    os_view_pop();
}

static void label_done_cb(lv_event_t *e)
{
    (void)e;
    const char *value = lv_textarea_get_text(s_label_ta);
    size_t len = strlen(value);
    if (len >= sizeof(s_draft.label)) {
        len = sizeof(s_draft.label) - 1;
        /* The persisted limit is bytes, while LVGL's textarea counts characters. */
        while (len && ((unsigned char)value[len] & 0xc0) == 0x80) {
            len--;
        }
    }
    memcpy(s_draft.label, value, len);
    s_draft.label[len] = '\0';
    os_input_hide();
    os_view_pop();
}

static void build_label(lv_obj_t *root)
{
    s_label_root = root;
    root_style(root);
    /* This pushed view can shrink above the keyboard. Cancel stays beside the
     * title; the keyboard's OK accepts the label without a covered footer. */
    lv_obj_set_style_pad_ver(root, 16, LV_PART_MAIN);
    lv_obj_set_scrollable(root, true);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_t *header = box(root, LV_FLEX_FLOW_ROW);
    lv_obj_set_size(header, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    text(header, T(A_LABEL), &aether_font_32, 0xffffff);
    lv_obj_t *cancel = button(header, T(A_CANCEL), 0x212a34, label_cancel_cb, NULL);
    lv_obj_set_width(cancel, LV_SIZE_CONTENT);
    s_label_ta = lv_textarea_create(root);
    lv_obj_set_size(s_label_ta, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_text_font(s_label_ta, &aether_font_26, LV_PART_MAIN);
    lv_textarea_set_one_line(s_label_ta, true);
    lv_textarea_set_max_length(s_label_ta, ALARM_LABEL_MAX - 1);
    lv_textarea_set_text(s_label_ta, s_draft.label);
    /* one_line resets the height to content; restore the physical touch size. */
    lv_obj_set_height(s_label_ta, OS_ROW_MIN);
    os_input_bind(s_label_ta);
    os_input_set_autocap(s_label_ta, true);
    lv_obj_add_event_cb(s_label_ta, label_done_cb, LV_EVENT_READY, NULL);
    s_label_done = button(root, T(A_DONE), 0x2477f0, label_done_cb, NULL);
    lv_obj_set_width(s_label_done, LV_PCT(100));
    os_input_set_kb_cb(label_keyboard);
}

static void label_cb(lv_event_t *e)
{
    (void)e;
    const os_view_t view = {.on_create = build_label, .on_destroy = label_destroy};
    os_view_push(&view);
}

static lv_obj_t *field(
    lv_obj_t *parent, const char *title, const char *value, lv_event_cb_t cb, lv_obj_t **preview)
{
    lv_obj_t *b = box(parent, LV_FLEX_FLOW_ROW);
    lv_obj_set_size(b, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x111a22), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(b, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(b, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(b, 8, LV_PART_MAIN);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    if (cb) {
        lv_obj_set_clickable(b, true);
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    }
    lv_obj_t *copy = box(b, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(copy, 0);
    lv_obj_set_height(copy, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(copy, 1);
    lv_obj_set_style_pad_row(copy, 6, LV_PART_MAIN);
    text(copy, title, &aether_font_20, 0xb0bec8);
    lv_obj_t *v = text(copy, value, &aether_font_26, 0xffffff);
    lv_obj_set_width(v, LV_PCT(100));
    lv_label_set_long_mode(v, LV_LABEL_LONG_MODE_DOTS);
    if (preview) {
        *preview = v;
    }
    if (cb) {
        text(b, LV_SYMBOL_RIGHT, &aether_font_26, 0xb0bec8);
    }
    return b;
}

/* One of the editor's two time rollers: hours (i = 0) or minutes (i = 1). */
static void time_roller(lv_obj_t *time, int i)
{
    lv_obj_t *col = box(time, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_size(col, 112, LV_SIZE_CONTENT);
    lv_obj_set_flex_align(col, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(col, 8, LV_PART_MAIN);
    text(col, T(i ? A_MINUTE : A_HOUR), &aether_font_20, 0xb0bec8);
    char opts[60 * 4 + 1] = {0};
    int count = i ? 60 : 24;
    for (int n = 0; n < count; n++) {
        char item[8];
        snprintf(item, sizeof(item), "%02d%s", n, n + 1 < count ? "\n" : "");
        strlcat(opts, item, sizeof(opts));
    }
    lv_obj_t *r = lv_roller_create(col);
    lv_obj_set_width(r, 112);
    lv_obj_set_style_text_font(r, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_font(r, &aether_display_64, LV_PART_SELECTED);
    lv_obj_set_style_bg_color(r, lv_color_hex(0x2477f0), LV_PART_SELECTED);
    lv_roller_set_options(r, opts, LV_ROLLER_MODE_INFINITE);
    lv_roller_set_visible_row_count(r, 3);
    lv_roller_set_selected(r, i ? s_draft.minute : s_draft.hour, LV_ANIM_OFF);
    lv_obj_set_gesture_bubble(r, false);
    if (i) {
        s_min_roller = r;
    } else {
        s_hour_roller = r;
    }
    lv_obj_add_event_cb(r, time_cb, LV_EVENT_VALUE_CHANGED, NULL);
}

/* The editor's left side: title, delete and the time rollers. */
static void editor_time(lv_obj_t *left)
{
    lv_obj_t *header = box(left, LV_FLEX_FLOW_ROW);
    lv_obj_set_size(header, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    text(header, T(A_ALARM), &aether_font_32, 0xffffff);
    if (s_edit_index >= 0) {
        lv_obj_t *del = button(header, LV_SYMBOL_TRASH, 0x080f10, delete_cb, NULL);
        lv_obj_set_width(del, OS_ROW_MIN);
    }

    lv_obj_t *time = box(left, LV_FLEX_FLOW_ROW);
    lv_obj_set_size(time, LV_PCT(100), 180);
    lv_obj_set_flex_align(time, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    for (int i = 0; i < 2; i++) {
        time_roller(time, i);
    }
}

/* The repeat days: a row of day buttons when wide, a field otherwise. */
static void editor_repeat(lv_obj_t *right)
{
    if (!s_editor_wide) {
        field(right, T(A_REPEAT), "", repeat_cb, &s_repeat_text);
        return;
    }
    lv_obj_set_flex_grow(right, 1);
    lv_obj_set_flex_align(right, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_t *repeat = box(right, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_size(repeat, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_row(repeat, 8, LV_PART_MAIN);
    text(repeat, T(A_REPEAT), &aether_font_20, 0xb0bec8);
    lv_obj_t *days = box(repeat, LV_FLEX_FLOW_ROW);
    lv_obj_set_size(days, LV_PCT(100), OS_TOUCH_FLOOR);
    lv_obj_set_flex_align(days, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    for (int i = 0; i < 7; i++) {
        s_day_btn[i] = day_button(days, i, OS_TOUCH_FLOOR);
    }
}

static void vibrate_switch(lv_obj_t *row)
{
    lv_obj_t *sw = lv_switch_create(row);
    lv_obj_set_size(sw, 64, 36);
    os_touch_reach(sw, 64, 36);
    if (s_draft.vibrate) {
        lv_obj_add_state(sw, LV_STATE_CHECKED);
    }
    lv_obj_add_event_cb(sw, vibrate_cb, LV_EVENT_VALUE_CHANGED, NULL);
    /* Leave room for the expanded touch target inside its row. */
    lv_obj_set_style_margin_right(sw, 26, LV_PART_MAIN);
}

static void snooze_dropdown(lv_obj_t *row)
{
    lv_obj_t *dd = lv_dropdown_create(row);
    lv_obj_set_size(dd, 156, OS_ROW_MIN);
    lv_obj_set_style_pad_hor(dd, 16, LV_PART_MAIN);
    lv_obj_set_style_text_font(dd, &aether_font_26, LV_PART_MAIN);
    lv_dropdown_set_options(dd, "5 min\n9 min\n10 min\n15 min\n20 min\n30 min");
    lv_obj_t *list = lv_dropdown_get_list(dd);
    lv_obj_set_style_text_font(list, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_text_line_space(list, 64, LV_PART_MAIN);
    static const int values[] = {5, 9, 10, 15, 20, 30};
    for (int n = 0; n < 6; n++) {
        if (values[n] == svc_alarms_snooze_minutes()) {
            lv_dropdown_set_selected(dd, n);
        }
    }
    lv_obj_add_event_cb(dd, snooze_len_cb, LV_EVENT_VALUE_CHANGED, NULL);
}

/* The vibrate and snooze rows. */
static void editor_options(lv_obj_t *right)
{
    lv_obj_t *options = box(right, s_editor_wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_size(options, LV_PCT(100), s_editor_wide ? OS_ROW_MIN : LV_SIZE_CONTENT);
    for (int i = 0; i < 2; i++) {
        lv_obj_t *row = box(options, LV_FLEX_FLOW_ROW);
        lv_obj_set_size(row, s_editor_wide ? 0 : LV_PCT(100), OS_ROW_MIN);
        if (s_editor_wide) {
            lv_obj_set_flex_grow(row, 1);
        }
        lv_obj_set_style_bg_color(row, lv_color_hex(0x111a22), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_radius(row, 16, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(row, s_editor_wide ? 8 : 16, LV_PART_MAIN);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        text(row, T(i ? A_SNOOZE : A_VIBRATE), &aether_font_26, 0xffffff);
        if (i) {
            snooze_dropdown(row);
        } else {
            vibrate_switch(row);
        }
    }
}

static void build_editor_face(lv_obj_t *root)
{
    s_editor_wide = is_wide();
    s_editor_dirty = false;
    s_repeat_text = s_label_text = NULL;
    memset(s_day_btn, 0, sizeof(s_day_btn));
    lv_obj_clean(root);
    root_style(root);
    lv_obj_set_flex_flow(root, s_editor_wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_column(root, 24, LV_PART_MAIN);

    lv_obj_t *left = box(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_size(left, s_editor_wide ? 264 : LV_PCT(100), s_editor_wide ? LV_PCT(100) : LV_SIZE_CONTENT);
    lv_obj_set_style_pad_row(left, 16, LV_PART_MAIN);
    if (s_editor_wide) {
        lv_obj_set_flex_align(left, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    }
    editor_time(left);

    lv_obj_t *right = box(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_size(right, s_editor_wide ? 0 : LV_PCT(100), s_editor_wide ? LV_PCT(100) : LV_SIZE_CONTENT);
    editor_repeat(right);
    field(right, T(A_LABEL), "", label_cb, &s_label_text);
    editor_options(right);

    lv_obj_t *save_parent = s_editor_wide ? left : root;
    if (!s_editor_wide) {
        lv_obj_t *spacer = box(root, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_size(spacer, 1, 0);
        lv_obj_set_flex_grow(spacer, 1);
    }
    lv_obj_t *save = button(save_parent, T(A_SAVE), 0x2477f0, save_cb, NULL);
    lv_obj_set_size(save, LV_PCT(100), s_editor_wide ? OS_ROW_MIN : OS_TOUCH_COMFY);
    refresh_draft();
}

static void editor_resize(lv_event_t *e)
{
    (void)e;
    /* The initial percentage-size layout needs no rebuild. Replacing controls
     * on that delayed notification can destroy one during its first press. */
    if (s_editor_wide != is_wide()) {
        s_editor_dirty = true;
    }
}

static void editor_tick(lv_timer_t *timer)
{
    (void)timer;
    /* Rebuilding here, outside SIZE_CHANGED, keeps LVGL's layout convergent.
     * Roller changes already live in the draft, including while another view
     * covers this editor. The label view and modal own their own input scopes. */
    if (s_editor_root && !pointer_pressed() && (s_editor_dirty || s_editor_wide != is_wide())) {
        build_editor_face(s_editor_root);
    }
}

static void build_editor(lv_obj_t *root)
{
    s_editor_root = root;
    build_editor_face(root);
    lv_obj_add_event_cb(root, editor_resize, LV_EVENT_SIZE_CHANGED, NULL);
    s_editor_tick = lv_timer_create(editor_tick, 80, NULL);
}

static void editor_destroy(void)
{
    os_modal_close();
    if (s_editor_tick) {
        lv_timer_delete(s_editor_tick);
    }
    s_editor_tick = NULL;
    s_editor_root = s_hour_roller = s_min_roller = s_repeat_text = s_label_text = NULL;
    memset(s_day_btn, 0, sizeof(s_day_btn));
}

static void open_editor(int index)
{
    s_edit_index = index;
    if (index < 0) {
        memset(&s_draft, 0, sizeof(s_draft));
        time_t t = time(NULL);
        struct tm lt;
        localtime_r(&t, &lt);
        s_draft.hour = (uint8_t)lt.tm_hour;
        s_draft.minute = (uint8_t)lt.tm_min;
        s_draft.enabled = true;
        s_draft.vibrate = true;
    } else if (!svc_alarms_get(index, &s_draft)) {
        return;
    }
    const os_view_t view = {.on_create = build_editor, .on_destroy = editor_destroy};
    os_view_push(&view);
}

/* --- list --- */

static void new_cb(lv_event_t *e)
{
    (void)e;
    if (svc_alarms_count() >= ALARM_MAX) {
        lv_obj_t *card = os_modal_open(OS_MODAL_CENTRE);
        lv_obj_set_style_text_font(card, &aether_font_26, LV_PART_MAIN);
        lv_obj_t *message = text(card, T(A_FULL), &aether_font_32, 0xffffff);
        lv_obj_set_width(message, LV_PCT(100));
        lv_obj_t *done = button(card, T(A_DONE), 0x2477f0, modal_close_cb, NULL);
        lv_obj_set_width(done, LV_PCT(100));
        return;
    }
    open_editor(-1);
}

static void row_cb(lv_event_t *e)
{
    if (os_list_click_blocked(s_list, e)) {
        return;
    }
    open_editor((int)(intptr_t)lv_event_get_user_data(e));
}

static void refresh_next(void)
{
    s_next_index = svc_alarms_next_index();
    int32_t due = svc_alarms_next_in();
    s_next_minute = due / 60;
    if (!s_next_text) {
        return;
    }
    alarm_t alarm;
    if (due <= 0 || !svc_alarms_get(s_next_index, &alarm)) {
        lv_label_set_text(s_next_text, T(A_NO_ENABLED));
        return;
    }
    char time[24];
    char value[128];
    fmt_time(&alarm, time, sizeof(time));
    if (due >= 3600) {
        snprintf(value, sizeof(value), "%s · %s · %s %d h %d min", T(A_NEXT), time, T(A_NEXT_IN),
            (int)(due / 3600), (int)((due % 3600) / 60));
    } else {
        snprintf(value, sizeof(value), "%s · %s · %s %d min", T(A_NEXT), time, T(A_NEXT_IN),
            due < 60 ? 1 : (int)(due / 60));
    }
    lv_label_set_text(s_next_text, value);
}

static void toggle_cb(lv_event_t *e)
{
    int index = (int)(intptr_t)lv_event_get_user_data(e);
    svc_alarms_set_enabled(index, lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED));
    refresh_next();
    s_rows_dirty = true;
}

static void list_row(lv_obj_t *parent, int index, void *user)
{
    (void)user;
    alarm_t alarm;
    if (!svc_alarms_get(index, &alarm)) {
        return;
    }
    bool wide = s_list_wide;
    lv_obj_t *row = box(parent, LV_FLEX_FLOW_ROW);
    lv_obj_set_size(row, LV_PCT(100), wide ? 108 : 192);
    lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_border_color(row, lv_color_hex(0x34434d), LV_PART_MAIN);
    lv_obj_set_style_border_width(row, 1, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(row, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_right(row, 26, LV_PART_MAIN);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_clickable(row, true);
    lv_obj_add_event_cb(row, row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)index);
    lv_obj_t *copy = box(row, wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(copy, 0);
    lv_obj_set_height(copy, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(copy, 1);
    lv_obj_set_style_pad_row(copy, 6, LV_PART_MAIN);
    lv_obj_set_flex_align(
        copy, LV_FLEX_ALIGN_START, wide ? LV_FLEX_ALIGN_CENTER : LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER);
    uint32_t fg;
    if (!alarm.enabled) {
        fg = 0xb0bec8;
    } else if (index == svc_alarms_next_index()) {
        fg = 0xf59f0b;
    } else {
        fg = 0xffffff;
    }
    char value[24];
    fmt_time(&alarm, value, sizeof(value));
    lv_obj_t *time = text(copy, value, wide ? &aether_display_48 : &aether_display_64, fg);
    if (wide) {
        lv_obj_set_width(time, os_time_is_24h() ? 212 : 264);
    }
    lv_obj_t *details = wide ? box(copy, LV_FLEX_FLOW_COLUMN) : copy;
    if (wide) {
        lv_obj_set_width(details, 0);
        lv_obj_set_height(details, LV_SIZE_CONTENT);
        lv_obj_set_flex_grow(details, 1);
        lv_obj_set_style_pad_row(details, 6, LV_PART_MAIN);
    }
    lv_obj_t *label = text(details, alarm.label[0] ? alarm.label : T(A_ALARM), &aether_font_26,
        alarm.enabled ? 0xffffff : 0xb0bec8);
    lv_obj_set_width(label, LV_PCT(100));
    lv_label_set_long_mode(label, wide ? LV_LABEL_LONG_MODE_DOTS : LV_LABEL_LONG_MODE_WRAP);
    char days[64];
    fmt_days(&alarm, days, sizeof(days));
    lv_obj_t *repeat = text(details, days, &aether_font_20, 0xb0bec8);
    lv_obj_set_width(repeat, LV_PCT(100));
    lv_label_set_long_mode(repeat, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_t *sw = lv_switch_create(row);
    lv_obj_set_size(sw, 64, 36);
    os_touch_reach(sw, 64, 36);
    if (alarm.enabled) {
        lv_obj_add_state(sw, LV_STATE_CHECKED);
    }
    lv_obj_add_event_cb(sw, toggle_cb, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)index);
}

static lv_obj_t *new_button(lv_obj_t *parent)
{
    lv_obj_t *b = button(parent, "", 0x2477f0, new_cb, NULL);
    lv_obj_clean(b);
    lv_obj_set_width(b, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(b, 8, LV_PART_MAIN);
    text(b, LV_SYMBOL_PLUS, &aether_font_26, 0xffffff);
    text(b, T(A_NEW), &aether_font_26, 0xffffff);
    return b;
}

static void build_list(lv_obj_t *root)
{
    s_list_dirty = false;
    s_rows_dirty = false;
    s_list_wide = is_wide();
    s_list = s_next_text = NULL;
    root_style(root);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    int count = svc_alarms_count();
    if (!count) {
        lv_obj_t *empty = os_empty(root, T(A_NONE), T(A_EMPTY_HINT));
        lv_obj_set_flex_grow(empty, 1);
        lv_obj_set_style_pad_all(empty, 0, LV_PART_MAIN);
        lv_obj_set_flex_align(empty, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        for (uint32_t i = 0; i < lv_obj_get_child_count(empty); i++) {
            lv_obj_set_style_text_align(lv_obj_get_child(empty, i), LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        }
        lv_obj_set_style_text_font(lv_obj_get_child(empty, 0), &aether_font_32, LV_PART_MAIN);
        lv_obj_t *icon = text(empty, AETHER_SYM_BELL, &aether_icons_40, 0xf59f0b);
        lv_obj_move_to_index(icon, 0);
        lv_obj_t *add = new_button(empty);
        lv_obj_set_height(add, OS_TOUCH_COMFY);
        return;
    }
    lv_obj_t *header = box(root, LV_FLEX_FLOW_ROW);
    lv_obj_set_size(header, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *copy = box(header, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(copy, 0);
    lv_obj_set_height(copy, LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(copy, 1);
    lv_obj_set_style_pad_row(copy, 8, LV_PART_MAIN);
    text(copy, T(A_NAME), &aether_font_32, 0xffffff);
    s_next_text = text(copy, "", &aether_font_20, 0xb0bec8);
    lv_obj_set_width(s_next_text, LV_PCT(100));
    lv_label_set_long_mode(s_next_text, LV_LABEL_LONG_MODE_WRAP);
    if (s_list_wide) {
        new_button(header);
    } else {
        lv_obj_t *add = button(header, LV_SYMBOL_PLUS, 0x2477f0, new_cb, NULL);
        lv_obj_set_width(add, OS_ROW_MIN);
    }
    refresh_next();
    s_list = os_list_create(root);
    os_list_set_virtual(s_list, s_list_wide ? 108 : 192);
    os_list_set(s_list, count, list_row, NULL);
}

static void list_resize(lv_event_t *e)
{
    (void)e;
    if (s_list_wide != is_wide()) {
        s_list_dirty = true;
    }
}

static void list_tick(lv_timer_t *timer)
{
    (void)timer;
    /* A next-alarm change must not delete a row between press and release. */
    if (!s_root || os_view_depth() != 1 || pointer_pressed()) {
        return;
    }
    if (s_list_dirty || s_list_wide != is_wide()) {
        lv_obj_clean(s_root);
        build_list(s_root);
    } else if (s_rows_dirty || s_next_index != svc_alarms_next_index() ||
               s_next_minute != svc_alarms_next_in() / 60) {
        refresh_next();
        s_rows_dirty = false;
        if (s_list) {
            os_list_refresh(s_list);
        }
    }
}

static void on_create(lv_obj_t *root)
{
    s_root = root;
    build_list(root);
    lv_obj_add_event_cb(root, list_resize, LV_EVENT_SIZE_CHANGED, NULL);
    s_list_tick = lv_timer_create(list_tick, 250, NULL);
}

static void on_resume(void)
{
    if (!s_root) {
        return;
    }
    lv_obj_clean(s_root);
    build_list(s_root);
}

static void on_destroy(void)
{
    if (s_list_tick) {
        lv_timer_delete(s_list_tick);
    }
    s_list_tick = NULL;
    editor_destroy();
    s_root = s_list = s_next_text = NULL;
}

static const os_app_t ALARMS_APP = {
    .id = "alarms",
    .name = alarms_name,
    .icon = AETHER_SYM_BELL,
    .color = 0xf59f0b,
    .on_create = on_create,
    .on_destroy = on_destroy,
    .on_resume = on_resume,
};

void app_alarms_register(void)
{
    os_app_register(&ALARMS_APP);
    /* Installed at boot, not on open: when an alarm rings the app is almost
     * certainly closed, and something still has to take the screen. */
    os_ring_init();
    svc_alarms_set_ring_cb(on_ring);
}
