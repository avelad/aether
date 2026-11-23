/* Timer renders svc_timer's countdown and describes the shared ringing screen.
 * The service owns the deadline, including while this app is closed. */
#include "aether_font.h"
#include "app_timer.h"
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "aether_icons.h"
#include "chrono.h"
#include "os_core.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_ring.h"
#include "os_time.h"
#include "os_ui.h"
#include "svc_timer.h"

#include "app_timer_i18n_T.inc"

static const char *T(int id)
{
    const char *s = T_STR[os_i18n_lang()][id];
    return s ? s : T_STR[OS_LANG_EN][id];
}
static char dec_sep(void)
{
    return os_i18n_lang() == OS_LANG_EN ? '.' : ',';
}

static const int PRESETS[] = {1, 3, 5, 10, 30};
#define PRESET_COUNT ((int)(sizeof(PRESETS) / sizeof(PRESETS[0])))
static const int32_t PRESET_COLUMNS[] = {LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_FR(1), LV_GRID_TEMPLATE_LAST};
static const int32_t PRESET_ROWS[] = {OS_ROW_MIN, OS_ROW_MIN, LV_GRID_TEMPLATE_LAST};
static lv_obj_t *s_root, *s_rollers[3], *s_presets[PRESET_COUNT];
static lv_obj_t *s_start, *s_duration_text, *s_hint, *s_arc, *s_big, *s_sub;
static lv_timer_t *s_tick;
static svc_timer_state_t s_shown = (svc_timer_state_t)-1;
static bool s_wide, s_resize_pending;
/* A view rebuild must not reset an unsaved duration, including after Cancel. */
static uint32_t s_duration;
static char s_opt_24[24 * 3 + 1], s_opt_60[60 * 3 + 1];
static void build(void);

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
static void set_text(lv_obj_t *label, const char *value)
{
    if (label && strcmp(lv_label_get_text(label), value) != 0) {
        lv_label_set_text(label, value);
    }
}
static lv_obj_t *pill(
    lv_obj_t *parent, const char *value, uint32_t bg, uint32_t fg, lv_event_cb_t cb, void *user)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, LV_PCT(100), OS_TOUCH_COMFY);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(b, 16, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_opa(b, LV_OPA_40, LV_STATE_DISABLED);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, user);
    lv_obj_t *label = text(b, value, &aether_font_26, fg);
    lv_obj_center(label);
    return b;
}
static void fill_options(void)
{
    char *p = s_opt_24;
    for (int i = 0; i < 24; i++) {
        p += sprintf(p, i ? "\n%02d" : "%02d", i);
    }
    p = s_opt_60;
    for (int i = 0; i < 60; i++) {
        p += sprintf(p, i ? "\n%02d" : "%02d", i);
    }
}
static void refresh_draft(void)
{
    char value[32];
    chrono_duration(s_duration, value, sizeof(value));
    set_text(s_duration_text, value);
    set_text(s_hint, T(s_duration ? T_BACKGROUND : T_ZERO));
    if (s_start) {
        if (s_duration) {
            lv_obj_remove_state(s_start, LV_STATE_DISABLED);
        } else {
            lv_obj_add_state(s_start, LV_STATE_DISABLED);
        }
    }
    for (int i = 0; i < PRESET_COUNT; i++) {
        if (s_presets[i]) {
            if (s_duration == (uint32_t)PRESETS[i] * 60) {
                lv_obj_add_state(s_presets[i], LV_STATE_CHECKED);
            } else {
                lv_obj_remove_state(s_presets[i], LV_STATE_CHECKED);
            }
        }
    }
}
static void roller_cb(lv_event_t *e)
{
    (void)e;
    s_duration = lv_roller_get_selected(s_rollers[0]) * 3600 + lv_roller_get_selected(s_rollers[1]) * 60 +
                 lv_roller_get_selected(s_rollers[2]);
    refresh_draft();
}
static void preset_cb(lv_event_t *e)
{
    s_duration = (uint32_t)(intptr_t)lv_event_get_user_data(e) * 60;
    const uint32_t values[] = {s_duration / 3600, s_duration / 60 % 60, s_duration % 60};
    for (int i = 0; i < 3; i++) {
        lv_roller_set_selected(s_rollers[i], values[i], LV_ANIM_OFF);
    }
    os_haptic_tick();
    refresh_draft();
}
static void start_cb(lv_event_t *e)
{
    (void)e;
    if (!s_duration) {
        return;
    }
    os_haptic_click();
    svc_timer_start(s_duration);
    build();
}
static void pause_cb(lv_event_t *e)
{
    (void)e;
    os_haptic_click();
    if (svc_timer_state() == SVC_TIMER_RUNNING) {
        svc_timer_pause();
    } else {
        svc_timer_resume();
    }
    build();
}
static void cancel_cb(lv_event_t *e)
{
    (void)e;
    os_haptic_click();
    svc_timer_cancel();
    build();
}
static void duration_caption(lv_obj_t *label, uint32_t seconds)
{
    char duration[32];
    char value[96];
    chrono_duration(seconds, duration, sizeof(duration));
    snprintf(value, sizeof(value), "%s \xC2\xB7 %s", T(T_DURATION), duration);
    set_text(label, value);
}
static void refresh_running(void)
{
    if (!s_big) {
        return;
    }
    int64_t left = svc_timer_remaining_ms();
    int64_t total = svc_timer_total_ms();
    char value[96];
    /* The last partial second still reads 00:01, never a premature 00:00. */
    chrono_format(chrono_ceil_seconds(left), value, sizeof(value), dec_sep(), false);
    const lv_font_t *font;
    if (strlen(value) > 8) {
        font = &aether_display_48;
    } else if (strlen(value) > 5) {
        font = &aether_display_64;
    } else {
        font = &aether_digits_88;
    }
    lv_obj_set_style_text_font(s_big, font, LV_PART_MAIN);
    set_text(s_big, value);
    if (s_arc && total > 0) {
        lv_arc_set_value(s_arc, (int32_t)(left * 1000 / total));
    }
    if (s_shown == SVC_TIMER_RUNNING) {
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        char end[16];
        chrono_end_time(tm.tm_hour, tm.tm_min, left, end, sizeof(end), os_time_is_24h());
        snprintf(value, sizeof(value), "%s %s", T(T_ENDS), end);
    } else {
        snprintf(value, sizeof(value), "%s", T(T_PAUSED_HINT));
    }
    set_text(s_sub, value);
    duration_caption(s_duration_text, (uint32_t)(total / 1000));
}
static lv_obj_t *note(lv_obj_t *parent, const char *value)
{
    lv_obj_t *label = text(parent, value, &aether_font_20, 0xb0bec8);
    lv_obj_set_width(label, LV_PCT(100));
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    return label;
}
static void build_idle(void)
{
    lv_obj_t *primary = box(s_root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_size(primary, s_wide ? LV_PCT(52) : LV_PCT(100), s_wide ? LV_PCT(100) : 0);
    if (!s_wide) {
        lv_obj_set_flex_grow(primary, 1);
    }
    text(primary, T(T_NAME), &aether_font_32, 0xffffff);
    lv_obj_t *editor = box(primary, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_size(editor, LV_PCT(100), 0);
    lv_obj_set_flex_grow(editor, 1);
    lv_obj_set_style_pad_row(editor, 24, LV_PART_MAIN);
    lv_obj_set_flex_align(editor, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *wheels = box(editor, LV_FLEX_FLOW_ROW);
    lv_obj_set_size(wheels, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    const int units[] = {T_HOURS, T_MINUTES, T_SECONDS};
    const uint32_t values[] = {s_duration / 3600, s_duration / 60 % 60, s_duration % 60};
    for (int i = 0; i < 3; i++) {
        lv_obj_t *col = box(wheels, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_size(col, 112, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_row(col, 8, LV_PART_MAIN);
        lv_obj_set_flex_align(col, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        text(col, T(units[i]), &aether_font_20, 0xb0bec8);
        lv_obj_t *roller = lv_roller_create(col);
        lv_obj_set_width(roller, 112);
        lv_obj_set_style_text_font(roller, &aether_font_26, LV_PART_MAIN);
        lv_obj_set_style_text_font(roller, &aether_display_64, LV_PART_SELECTED);
        lv_obj_set_style_bg_color(roller, lv_color_hex(0x2477f0), LV_PART_SELECTED);
        lv_roller_set_options(roller, i ? s_opt_60 : s_opt_24, LV_ROLLER_MODE_INFINITE);
        lv_roller_set_visible_row_count(roller, 3);
        lv_roller_set_selected(roller, values[i], LV_ANIM_OFF);
        lv_obj_set_gesture_bubble(roller, false);
        s_rollers[i] = roller;
        lv_obj_add_event_cb(roller, roller_cb, LV_EVENT_VALUE_CHANGED, NULL);
    }
    s_duration_text = text(editor, "", &aether_font_26, 0xb0bec8);
    lv_obj_t *controls = box(s_root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_size(controls, s_wide ? 0 : LV_PCT(100), s_wide ? LV_PCT(100) : LV_SIZE_CONTENT);
    if (s_wide) {
        lv_obj_set_flex_grow(controls, 1);
        lv_obj_set_flex_align(controls, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    }
    text(controls, T(T_PRESETS), &aether_font_20, 0xb0bec8);
    lv_obj_t *presets = box(controls, LV_FLEX_FLOW_ROW);
    lv_obj_set_size(presets, LV_PCT(100), 2 * OS_ROW_MIN + 16);
    lv_obj_set_grid_dsc_array(presets, PRESET_COLUMNS, PRESET_ROWS);
    for (int i = 0; i < PRESET_COUNT; i++) {
        char value[16];
        snprintf(value, sizeof(value), "%d min", PRESETS[i]);
        lv_obj_t *b = pill(presets, value, 0x111a22, 0xffffff, preset_cb, (void *)(intptr_t)PRESETS[i]);
        lv_obj_set_style_radius(b, 16, LV_PART_MAIN);
        lv_obj_set_style_bg_color(b, lv_color_hex(0x2477f0), LV_STATE_CHECKED);
        lv_obj_set_grid_cell(b, LV_GRID_ALIGN_STRETCH, i % 3, 1, LV_GRID_ALIGN_STRETCH, i / 3, 1);
        s_presets[i] = b;
    }
    s_start = pill(controls, T(T_START), 0x123a22, 0x3fb950, start_cb, NULL);
    s_hint = note(controls, "");
    refresh_draft();
}
static void build_running(bool paused)
{
    lv_obj_t *primary = box(s_root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_size(primary, s_wide ? LV_PCT(48) : LV_PCT(100), s_wide ? LV_PCT(100) : 0);
    if (!s_wide) {
        lv_obj_set_flex_grow(primary, 1);
    }
    lv_obj_set_style_pad_row(primary, s_wide ? 12 : 18, LV_PART_MAIN);
    lv_obj_set_flex_align(primary, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    text(primary, T(T_NAME), &aether_font_32, 0xffffff);
    text(primary, T(paused ? T_PAUSED : T_RUNNING), &aether_font_26, paused ? 0xb0bec8 : 0xf59f0b);
    int size = s_wide ? 320 : 360;
    lv_obj_t *dial = box(primary, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_size(dial, size, size);
    lv_obj_set_layout(dial, LV_LAYOUT_NONE);
    s_arc = lv_arc_create(dial);
    lv_obj_set_size(s_arc, LV_PCT(100), LV_PCT(100));
    lv_arc_set_rotation(s_arc, 270);
    lv_arc_set_bg_angles(s_arc, 0, 360);
    lv_arc_set_range(s_arc, 0, 1000);
    lv_obj_remove_style(s_arc, NULL, LV_PART_KNOB);
    lv_obj_set_clickable(s_arc, false);
    lv_obj_set_style_arc_width(s_arc, 16, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_arc, 16, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_arc, lv_color_hex(0x243039), LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_arc, lv_color_hex(paused ? 0xb0bec8 : 0xf59f0b), LV_PART_INDICATOR);
    lv_obj_t *copy = box(dial, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_size(copy, size - 48, LV_SIZE_CONTENT);
    lv_obj_set_flex_align(copy, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_big = text(copy, "", &aether_digits_88, 0xffffff);
    s_sub = text(copy, "", &aether_font_20, 0xb0bec8);
    lv_obj_set_width(s_sub, LV_PCT(100));
    lv_obj_set_style_text_align(s_sub, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    s_duration_text = text(copy, "", &aether_font_20, 0xb0bec8);
    lv_obj_set_width(s_duration_text, LV_PCT(100));
    lv_obj_set_style_text_align(s_duration_text, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_center(copy);
    lv_obj_t *controls = box(s_root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_size(controls, s_wide ? 0 : LV_PCT(100), s_wide ? LV_PCT(100) : LV_SIZE_CONTENT);
    if (s_wide) {
        lv_obj_set_flex_grow(controls, 1);
        lv_obj_set_flex_align(controls, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    }
    lv_obj_t *buttons = box(controls, s_wide ? LV_FLEX_FLOW_COLUMN : LV_FLEX_FLOW_ROW);
    lv_obj_set_size(buttons, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_t *pause = pill(buttons, T(paused ? T_RESUME : T_PAUSE), paused ? 0x123a22 : 0x232a33,
        paused ? 0x3fb950 : 0xffffff, pause_cb, NULL);
    lv_obj_t *cancel = pill(buttons, T(T_CANCEL), 0x3d1518, 0xff666b, cancel_cb, NULL);
    if (!s_wide) {
        lv_obj_set_width(pause, 0);
        lv_obj_set_flex_grow(pause, 1);
        lv_obj_set_width(cancel, 0);
        lv_obj_set_flex_grow(cancel, 1);
    }
    note(controls, T(paused ? T_PAUSED_BACKGROUND : T_BACKGROUND));
    refresh_running();
}
static void build(void)
{
    if (!s_root) {
        return;
    }
    s_wide = is_wide();
    s_resize_pending = false;
    lv_obj_clean(s_root);
    memset(s_rollers, 0, sizeof(s_rollers));
    memset(s_presets, 0, sizeof(s_presets));
    s_start = s_duration_text = s_hint = s_arc = s_big = s_sub = NULL;
    s_shown = svc_timer_state();
    lv_obj_set_flex_flow(s_root, s_wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_column(s_root, s_shown == SVC_TIMER_IDLE ? 40 : 48, LV_PART_MAIN);
    if (s_shown == SVC_TIMER_RUNNING || s_shown == SVC_TIMER_PAUSED) {
        build_running(s_shown == SVC_TIMER_PAUSED);
    } else {
        build_idle();
    }
}
static void resize_cb(lv_event_t *e)
{
    (void)e;
    /* No widget creation/deletion from SIZE_CHANGED: the timer does the work. */
    if (s_wide != is_wide()) {
        s_resize_pending = true;
    }
}
static void tick_cb(lv_timer_t *timer)
{
    (void)timer;
    svc_timer_state_t state = svc_timer_state();
    if (state != s_shown || s_resize_pending || s_wide != is_wide()) {
        if (!pointer_pressed()) {
            build();
        }
        return;
    }
    if (state == SVC_TIMER_RUNNING || state == SVC_TIMER_PAUSED) {
        refresh_running();
    }
}
static void on_create(lv_obj_t *root)
{
    s_root = root;
    fill_options();
    int64_t total = svc_timer_total_ms();
    /* A completed run still retains its total for Repeat. That old value must
     * not overwrite a new, unsaved duration when the idle editor reopens. */
    if (total > 0 && svc_timer_state() != SVC_TIMER_IDLE) {
        s_duration = (uint32_t)(total / 1000);
    }
    lv_obj_set_style_bg_color(root, lv_color_hex(os_ui_color_bg()), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_text_font(root, &aether_font_26, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(root, 32, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(root, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 24, LV_PART_MAIN);
    lv_obj_set_scrollable(root, false);
    build();
    lv_obj_add_event_cb(root, resize_cb, LV_EVENT_SIZE_CHANGED, NULL);
    s_tick = lv_timer_create(tick_cb, 200, NULL);
}
static void on_destroy(void)
{
    if (s_tick) {
        lv_timer_delete(s_tick);
    }
    s_tick = NULL;
    s_root = s_start = s_duration_text = s_hint = s_arc = s_big = s_sub = NULL;
    memset(s_rollers, 0, sizeof(s_rollers));
    memset(s_presets, 0, sizeof(s_presets));
    s_shown = (svc_timer_state_t)-1;
}

/* The service rings from its task. Every descriptor callback below runs on
 * LVGL; no notification card duplicates the screen, sound or vibration. */
static void ring_text(char *big, size_t big_n, char *sub, size_t sub_n)
{
    char value[32];
    int64_t overtime = svc_timer_overtime_ms();
    chrono_format(overtime, value, sizeof(value), dec_sep(), false);
    snprintf(big, big_n, "\xE2\x88\x92%s", value);
    chrono_duration(overtime / 1000, value, sizeof(value));
    snprintf(sub, sub_n, T(T_OVERDUE), value);
}
static void ring_detail(char *buf, size_t n)
{
    char duration[32];
    chrono_duration(svc_timer_total_ms() / 1000, duration, sizeof(duration));
    snprintf(buf, n, "%s \xC2\xB7 %s", T(T_DURATION), duration);
}
static void ring_chip(char *buf, size_t n)
{
    char value[24];
    chrono_format(svc_timer_overtime_ms(), value, sizeof(value), dec_sep(), false);
    snprintf(buf, n, "%s \xC2\xB7 -%s", T(T_NAME), value);
}
static const char *ring_title(void)
{
    return T(T_DONE);
}
static const char *ring_repeat_label(void)
{
    return T(T_REPEAT);
}
static const char *ring_stop_label(void)
{
    return T(T_STOP);
}
static void ring_repeat(void)
{
    svc_timer_repeat();
}
static void ring_stop(void)
{
    svc_timer_ack();
}
static const os_ring_desc_t RING = {
    .icon = AETHER_SYM_TIMER,
    .color = 0xf59f0b,
    .title = ring_title,
    .text = ring_text,
    .detail = ring_detail,
    .chip = ring_chip,
    .label = {ring_repeat_label, ring_stop_label},
    .action = {ring_repeat, ring_stop},
};
static void on_ring(void)
{
    os_ring_raise(OS_RING_TIMER, &RING, true);
}
static const char *name(void)
{
    return T(T_NAME);
}
static const os_app_t APP = {
    .id = "timer",
    .name = name,
    .icon = AETHER_SYM_TIMER,
    .color = 0xc2410c,
    .on_create = on_create,
    .on_destroy = on_destroy,
};
void app_timer_register(void)
{
    os_app_register(&APP);
    os_ring_init();
    svc_timer_set_ring_cb(on_ring);
}
