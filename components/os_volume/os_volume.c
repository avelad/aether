#include "os_palette.h"
#include "os_volume.h"
#include "volume_policy.h"
#include "board.h"
#include "board_volume_keys.h"
#include "aether_font.h"
#include "aether_icons.h"
#include "os_metrics.h"
#include "os_fmt.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#define PANEL_VISIBLE_MS 1800u
#define PANEL_W          112
#define TRACK_W          12
#define MUTE_W           64
static const char *TAG = "os_volume";
static atomic_int s_value = 90;
static atomic_uint s_generation, s_changed_at;
static atomic_int s_key_delta;
static atomic_bool s_touch_owns_volume;
static lv_obj_t *s_touch_slider;
static bool (*s_persist)(int);
static bool s_initialized;
static int s_last_nonzero = 90;
static volume_button_t s_up, s_down;
static lv_obj_t *s_panel, *s_slider, *s_icon, *s_percent;
static lv_obj_t *s_shade, *s_settings, *s_settings_percent;
static bool s_settings_audio_hidden;
static uint32_t s_shown_at;
static int s_drawn = -1, s_width, s_height;
static bool (*s_screen_on)(void), (*s_locked)(void);
static bool (*s_navigation_visible)(void);
static bool s_rail;
static lv_obj_t *(*s_settings_reader)(void);

void os_volume_set_ui_readers(bool (*screen_on)(void), bool (*locked)(void),
    lv_obj_t *(*settings_control)(void), bool (*navigation_visible)(void))
{
    s_screen_on = screen_on;
    s_locked = locked;
    s_settings_reader = settings_control;
    s_navigation_visible = navigation_visible;
}

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}
bool os_volume_supported(void)
{
    board_target_t target = board_info()->target;
    return target == BOARD_TARGET_T_DISPLAY_P4_V2 || target == BOARD_TARGET_T_DISPLAY_P4_AIR;
}

int os_volume_value(void)
{
    return atomic_load(&s_value);
}

/* The GPIO cadence stays independent of an expensive app redraw. This worker
 * never takes the LVGL lock; its priority is below the UI's. */
static void key_worker(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(VOLUME_POLL_MS));
        bool up = false, down = false;
        if (!board_volume_keys_read(&up, &down)) {
            continue;
        }
        int delta = volume_buttons_poll(&s_up, &s_down, up, down, now_ms());
        if (delta && !atomic_load(&s_touch_owns_volume)) {
            atomic_fetch_add(&s_key_delta, delta);
        }
    }
}

static void touch_owner(lv_event_t *event)
{
    lv_obj_t *target = lv_event_get_target(event);
    if (lv_event_get_code(event) == LV_EVENT_PRESSED) {
        s_touch_slider = target;
        atomic_store(&s_touch_owns_volume, true);
    } else if (s_touch_slider == target) {
        s_touch_slider = NULL;
        atomic_store(&s_touch_owns_volume, false);
    }
}

static void bind_touch_owner(lv_obj_t *slider)
{
    lv_obj_add_event_cb(slider, touch_owner, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(slider, touch_owner, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(slider, touch_owner, LV_EVENT_PRESS_LOST, NULL);
}

/* No LVGL calls or UI mutex here. Multiple changes coalesce into one value;
 * flash writes start only after five seconds since an actual value change. */
static void volume_worker(void *arg)
{
    unsigned applied = UINT32_MAX;
    int stored = (int)(intptr_t)arg;
    uint32_t retry_at = 0;
    bool retry = false;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(VOLUME_POLL_MS));
        unsigned generation = atomic_load(&s_generation);
        if (generation & 1u) {
            continue; /* UI is publishing a new snapshot. */
        }
        int value = atomic_load(&s_value);
        uint32_t changed_at = atomic_load(&s_changed_at);
        if (generation != atomic_load(&s_generation)) {
            continue;
        }
        if (generation != applied && board_audio_ready() && board_set_volume((uint8_t)value) == ESP_OK) {
            applied = generation;
        }
        uint32_t now = now_ms();
        if (value == stored || !volume_save_due(now, changed_at) || (retry && now - retry_at < 1000u)) {
            continue;
        }
        if (generation != atomic_load(&s_generation)) {
            continue;
        }
        if (s_persist && s_persist(value)) {
            stored = value;
            retry = false;
        } else {
            retry = true;
            retry_at = now;
            ESP_LOGW(TAG, "volume preference could not be saved; retrying");
        }
    }
}

static void publish(int percent)
{
    if (percent < 0) {
        percent = 0;
    }
    if (percent > 100) {
        percent = 100;
    }
    if (percent == atomic_load(&s_value)) {
        return;
    }
    atomic_fetch_add(&s_generation, 1u);
    atomic_store(&s_value, percent);
    atomic_store(&s_changed_at, now_ms());
    atomic_fetch_add(&s_generation, 1u);
    if (percent > 0) {
        s_last_nonzero = percent;
    }
}

static bool visible(lv_obj_t *obj)
{
    return obj && lv_obj_is_valid(obj) && lv_obj_is_visible(obj);
}

static lv_obj_t *visible_control(void)
{
    if (!s_locked || s_locked()) {
        return NULL;
    }
    /* The shade has no volume slider, and covers any Settings feedback. */
    if (visible(s_shade)) {
        return NULL;
    }
    return visible(s_settings) ? s_settings : NULL;
}

static bool dragging(void)
{
    return (s_slider && lv_obj_has_state(s_slider, LV_STATE_PRESSED)) ||
           (s_settings && lv_obj_has_state(s_settings, LV_STATE_PRESSED));
}

static void hide_panel(void)
{
    if (s_panel && !lv_obj_is_hidden(s_panel)) {
        lv_obj_set_hidden(s_panel, true);
    }
}

static void slider_event(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_VALUE_CHANGED) {
        publish(lv_slider_get_value(lv_event_get_target(event)));
    }
    s_shown_at = now_ms();
}

static void mute_event(lv_event_t *event)
{
    (void)event;
    publish(os_volume_value() == 0 ? s_last_nonzero : 0);
    s_shown_at = now_ms();
}

static void panel_create(void)
{
    s_panel = lv_obj_create(lv_layer_top());
    lv_obj_set_style_text_font(s_panel, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_panel, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_panel, lv_color_hex(OS_C_CARD), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_panel, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_panel, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_panel, 48, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_panel, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(s_panel, false);
    /* Blank capsule space must not tap apps or swipe the lock screen below. */
    lv_obj_set_clickable(s_panel, true);
    lv_obj_set_gesture_bubble(s_panel, false);
    lv_obj_set_hidden(s_panel, true);
    s_percent = lv_label_create(s_panel);
    lv_obj_set_style_text_font(s_percent, &aether_font_20, LV_PART_MAIN);
    s_slider = lv_slider_create(s_panel);
    lv_slider_set_range(s_slider, 0, 100);
    lv_obj_set_style_bg_color(s_slider, lv_color_hex(OS_C_BTN), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_slider, lv_color_hex(OS_C_BLUE), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_slider, lv_color_hex(OS_C_BLUE), LV_PART_KNOB);
    lv_obj_set_style_bg_opa(s_slider, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_slider, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(s_slider, 12, LV_PART_MAIN);
    lv_obj_set_style_radius(s_slider, 12, LV_PART_INDICATOR);
    lv_obj_set_style_pad_all(s_slider, 8, LV_PART_KNOB);
    /* A slim track with a 96 px effective target, clear of the mute button. */
    lv_obj_set_ext_click_area(s_slider, (OS_ROW_MIN - TRACK_W) / 2);
    lv_obj_set_style_pad_all(s_slider, 0, LV_PART_MAIN);
    lv_obj_set_gesture_bubble(s_slider, false);
    bind_touch_owner(s_slider);
    lv_obj_add_event_cb(s_slider, slider_event, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s_slider, slider_event, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_slider, slider_event, LV_EVENT_PRESS_LOST, NULL);
    lv_obj_t *mute = lv_button_create(s_panel);
    lv_obj_set_size(mute, MUTE_W, MUTE_W);
    lv_obj_set_ext_click_area(mute, (OS_ROW_MIN - MUTE_W) / 2);
    lv_obj_set_style_radius(mute, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(mute, lv_color_hex(OS_C_BTN), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(mute, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(mute, 0, LV_PART_MAIN);
    lv_obj_set_gesture_bubble(mute, false);
    lv_obj_add_event_cb(mute, mute_event, LV_EVENT_CLICKED, NULL);
    s_icon = lv_label_create(mute);
    lv_obj_set_style_text_font(s_icon, &aether_icons_40, LV_PART_MAIN);
    lv_obj_center(s_icon);
    s_drawn = -1;
}

static void panel_layout(void)
{
    int width = lv_display_get_horizontal_resolution(NULL);
    int height = lv_display_get_vertical_resolution(NULL);
    bool rail = width > height && s_navigation_visible && s_navigation_visible();
    if (width == s_width && height == s_height && rail == s_rail) {
        return;
    }
    s_width = width;
    s_height = height;
    s_rail = rail;
    bool wide = width > height;
    int panel_height = wide ? 320 : 384;
    int top = wide ? OS_STATUSBAR_H + 16 : OS_STATUSBAR_H + 64;
    lv_obj_set_size(s_panel, PANEL_W, panel_height);
    /* Leave the landscape navigation rail clear. */
    lv_obj_set_pos(s_panel, width - PANEL_W - 16 - (rail ? OS_ROW_MIN : 0), top);
    lv_obj_align(s_percent, LV_ALIGN_TOP_MID, 0, 20);
    lv_obj_set_size(s_slider, TRACK_W, panel_height - 248);
    lv_obj_align(s_slider, LV_ALIGN_TOP_MID, 0, 80);
    lv_obj_align(lv_obj_get_parent(s_icon), LV_ALIGN_BOTTOM_MID, 0, -24);
}

static void percent_sync(lv_obj_t *slider, lv_obj_t *label, int value)
{
    if (!slider || !lv_obj_is_valid(slider)) {
        return;
    }
    if (!lv_obj_has_state(slider, LV_STATE_PRESSED) && lv_slider_get_value(slider) != value) {
        lv_slider_set_value(slider, value, LV_ANIM_OFF);
    }
    if (label && lv_obj_is_valid(label)) {
        char text[16];
        os_fmt_percent(text, sizeof text, value, 0);
        if (strcmp(lv_label_get_text(label), text) != 0) {
            lv_label_set_text(label, text);
        }
    }
}

static void controls_deleted(lv_event_t *event)
{
    lv_obj_t *target = lv_event_get_target(event);
    if (target == s_touch_slider) {
        s_touch_slider = NULL;
        atomic_store(&s_touch_owns_volume, false);
    }
    if (target == s_shade) {
        s_shade = NULL;
    }
    if (target == s_settings) {
        s_settings = s_settings_percent = NULL;
        s_settings_audio_hidden = false;
    }
}

static void percent_set(lv_obj_t *label, int value)
{
    char t[16];
    os_fmt_percent(t, sizeof t, value, 0);
    lv_label_set_text(label, t);
}

static lv_obj_t *add_percent(lv_obj_t *slider)
{
    lv_obj_t *label = lv_label_create(lv_obj_get_parent(slider));
    lv_obj_set_style_text_font(label, &aether_font_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
    lv_obj_add_event_cb(slider, controls_deleted, LV_EVENT_DELETE, NULL);
    bind_touch_owner(slider);
    percent_set(label, os_volume_value());
    return label;
}

void os_volume_bind_shade(lv_obj_t *shade)
{
    if (!os_volume_supported() || s_shade == shade) {
        return;
    }
    s_shade = shade;
    lv_obj_add_event_cb(shade, controls_deleted, LV_EVENT_DELETE, NULL);
}

static void show_panel(void)
{
    s_shown_at = now_ms();
    if (!board_audio_ready() || !s_screen_on || !s_screen_on() || visible_control()) {
        hide_panel();
        return;
    }
    if (!s_panel) {
        panel_create();
    }
    panel_layout();
    lv_obj_set_hidden(s_panel, false);
}

void os_volume_set(int percent)
{
    if (!os_volume_supported() || !board_audio_ready()) {
        return;
    }
    publish(percent);
}

bool os_volume_panel_visible(void)
{
    return visible(s_panel);
}

static void audio_visibility(lv_obj_t *slider, bool *owned_hide, bool available)
{
    if (!slider) {
        return;
    }
    lv_obj_t *row = lv_obj_get_parent(slider);
    /* Restore only a hide that belongs to audio availability. A caller can
     * hide a row for another reason without the volume timer undoing it. */
    if (available && *owned_hide) {
        lv_obj_set_hidden(row, false);
        *owned_hide = false;
    } else if (!available && !lv_obj_is_hidden(row)) {
        lv_obj_set_hidden(row, true);
        *owned_hide = true;
    }
}

static void volume_tick(lv_timer_t *timer)
{
    (void)timer;
    lv_obj_t *settings = s_settings_reader ? s_settings_reader() : NULL;
    if (settings != s_settings) {
        s_settings = settings;
        s_settings_audio_hidden = false;
        s_settings_percent = settings ? add_percent(settings) : NULL;
    }
    int delta = atomic_exchange(&s_key_delta, 0);
    if (delta && board_audio_ready() && !dragging()) {
        publish(os_volume_value() + delta);
        show_panel();
    }
    int value = os_volume_value();
    bool available = board_audio_ready();
    audio_visibility(s_settings, &s_settings_audio_hidden, available);
    percent_sync(s_settings, s_settings_percent, value);
    if (!s_panel) {
        return;
    }
    if (!available || !s_screen_on || !s_screen_on() || visible_control() ||
        (!dragging() && now_ms() - s_shown_at >= PANEL_VISIBLE_MS)) {
        hide_panel();
    }
    if (!os_volume_panel_visible()) {
        return;
    }
    panel_layout();
    bool locked = !s_locked || s_locked();
    lv_obj_t *mute = lv_obj_get_parent(s_icon);
    lv_obj_set_clickable(s_slider, !locked);
    lv_obj_set_clickable(mute, !locked);
    if (s_drawn != value) {
        lv_slider_set_value(s_slider, value, LV_ANIM_OFF);
        percent_set(s_percent, value);
        lv_label_set_text(s_icon, value ? AETHER_SYM_VOLUME : AETHER_SYM_SILENT);
        s_drawn = value;
    }
    lv_obj_t *layer = lv_layer_top();
    if (lv_obj_get_child(layer, -1) != s_panel) {
        lv_obj_move_foreground(s_panel);
    }
}

void os_volume_init(int initial, bool (*persist)(int))
{
    if (s_initialized || !os_volume_supported()) {
        return;
    }
    atomic_store(&s_value, initial);
    atomic_store(&s_changed_at, now_ms());
    s_last_nonzero = initial > 0 ? initial : 90;
    s_persist = persist;
    if (xTaskCreatePinnedToCore(volume_worker, "volume", 3072, (void *)(intptr_t)initial, 3, NULL, 1) !=
        pdPASS) {
        ESP_LOGE(TAG, "volume persistence worker could not start");
    }
    if (!board_volume_keys_start()) {
        ESP_LOGW(TAG, "volume GPIO initialization failed");
    }
    bool up = false, down = false;
    board_volume_keys_read(&up, &down);
    volume_buttons_poll(&s_up, &s_down, up, down, now_ms());
    if (xTaskCreatePinnedToCore(key_worker, "volume_keys", 2048, NULL, 3, NULL, 1) != pdPASS) {
        ESP_LOGE(TAG, "volume key worker could not start");
    }
    lv_timer_create(volume_tick, VOLUME_POLL_MS, NULL);
    s_initialized = true;
}
