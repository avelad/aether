#include "aether_font.h"
#include "aether_icons.h"
#include "os_palette.h"
#include "os_setup.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdatomic.h>

#include "board.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "nvs.h"
#include "os_i18n.h"
#include "os_input.h"
#include "os_magcal.h"
#include "os_modal.h"
#include "os_metrics.h"
#include "os_power.h"
#include "os_time.h"
#include "os_ui.h"

#define DEFAULT_NAME "Aether-P4"
#define SPLASH_MS    1300
#define PIN_LEN      6

#include "os_setup_i18n_W.inc"
static const char *W(int id)
{
    const char *s = W_STR[os_i18n_lang()][id];
    return s ? s : W_STR[OS_LANG_EN][id];
}

typedef enum {
    LANGUAGE,
    NAME,
    CLOCK,
    LOCK,
    CARD,
    COMPASS,
    READY
} step_t;
static step_t s_step;
static char s_name[32] = DEFAULT_NAME;
static char s_draft_name[32], s_pin[PIN_LEN + 1], s_first_pin[PIN_LEN + 1];
static char s_date[11], s_clock[6];
static int s_zone, s_pin_phase;
static int s_rotation, s_keyboard_height;
static bool s_manual, s_use_pin, s_active, s_calibrated;
static time_t s_manual_epoch;
static int64_t s_clock_entered;
static void (*s_done)(void);
static lv_obj_t *s_header, *s_counter, *s_body, *s_intro, *s_fields, *s_actions;
static lv_obj_t *s_band, *s_surface, *s_nav;
static lv_obj_t *s_back, *s_next, *s_error, *s_name_ta, *s_pin_ta, *s_date_ta, *s_clock_ta;
static lv_timer_t *s_card_timer;
static atomic_bool s_card_busy;
static void show_step(step_t step);

static bool first_boot_done(void)
{
    nvs_handle_t h;
    int32_t v = 0;
    if (nvs_open("setup", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_i32(h, "done", &v);
        nvs_close(h);
    }
    return v != 0;
}

static void load_prefs(void)
{
    nvs_handle_t h;
    if (nvs_open("setup", NVS_READONLY, &h) == ESP_OK) {
        size_t len = sizeof(s_name);
        nvs_get_str(h, "name", s_name, &len);
        nvs_close(h);
    }
}

const char *os_setup_device_name(void)
{
    return s_name;
}
bool os_setup_set_device_name(const char *name)
{
    if (!name || !name[0] || strlen(name) >= sizeof s_name) {
        return false;
    }
    nvs_handle_t h;
    if (nvs_open("setup", NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    esp_err_t err = nvs_set_str(h, "name", name);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err != ESP_OK) {
        return false;
    }
    strlcpy(s_name, name, sizeof s_name);
    return true;
}

/* No draft is written to NVS. The completion marker is committed only after
 * every preference has been stored; any interrupted attempt starts at LANGUAGE. */
static bool store_string(const char *ns, const char *key, const char *value)
{
    nvs_handle_t h;
    if (nvs_open(ns, NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    esp_err_t e = nvs_set_str(h, key, value);
    if (e == ESP_OK) {
        e = nvs_commit(h);
    }
    nvs_close(h);
    return e == ESP_OK;
}

static bool save_prefs(void)
{
    if (!store_string("lock", "pin", s_use_pin ? s_pin : "") ||
        !store_string("time", "tz", os_time_zone_posix(s_zone)) ||
        !store_string("time", "tzlabel", os_time_zone_label(s_zone)) ||
        !store_string("setup", "name", s_draft_name)) {
        return false;
    }
    nvs_handle_t h;
    if (nvs_open("i18n", NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    esp_err_t e = nvs_set_i32(h, "lang", (int32_t)os_i18n_lang());
    if (e == ESP_OK) {
        e = nvs_commit(h);
    }
    nvs_close(h);
    if (e != ESP_OK) {
        return false;
    }
    if (nvs_open("display", NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    e = nvs_set_i32(h, "rot", s_rotation);
    if (e == ESP_OK) {
        e = nvs_set_i32(h, "kbdrot", s_rotation == 90);
    }
    if (e == ESP_OK) {
        e = nvs_commit(h);
    }
    nvs_close(h);
    if (e != ESP_OK) {
        return false;
    }
    os_time_init();
    if (s_manual) {
        os_time_set_utc((int64_t)s_manual_epoch + (esp_timer_get_time() - s_clock_entered) / 1000000);
    }
    if (nvs_open("setup", NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    e = nvs_set_i32(h, "done", 1);
    if (e == ESP_OK) {
        e = nvs_commit(h);
    }
    nvs_close(h);
    return e == ESP_OK;
}

static lv_obj_t *box(lv_obj_t *parent, lv_flex_flow_t flow)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_width(o, LV_PCT(100));
    lv_obj_set_height(o, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(o, flow);
    lv_obj_set_style_pad_row(o, 16, 0);
    lv_obj_set_style_pad_column(o, 16, 0);
    lv_obj_set_clickable(o, false);
    lv_obj_set_scrollable(o, false);
    return o;
}

static lv_obj_t *label(lv_obj_t *p, const char *text, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = lv_label_create(p);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    return l;
}

static lv_obj_t *button(lv_obj_t *p, const char *text, lv_event_cb_t cb, bool primary)
{
    lv_obj_t *b = lv_button_create(p);
    lv_obj_set_size(b, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_radius(b, 20, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(primary ? OS_C_BLUE : OS_C_CARD), 0);
    lv_obj_set_style_pad_all(b, 12, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *l = label(b, text, &aether_font_26, OS_C_TEXT);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(l);
    return b;
}

static void header_reach(lv_event_t *e)
{
    /* LVGL searches overflowing children only inside the parent's extended
     * draw bounds. Include the rotation button's invisible 24 px reach. */
    lv_event_set_ext_draw_size(e, 24);
}

static void layout(lv_event_t *e)
{
    (void)e;
    if (!s_active || !s_body || !s_nav) {
        return;
    }
    bool wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    lv_obj_set_flex_flow(s_band, wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_height(s_band, lv_display_get_vertical_resolution(NULL) - s_keyboard_height);
    lv_obj_set_size(s_surface, wide ? 0 : LV_PCT(100), wide ? LV_PCT(100) : 0);
    lv_obj_set_flex_grow(s_surface, 1);
    lv_obj_set_hidden(s_header, s_keyboard_height > 0);
    lv_obj_set_hidden(s_intro, s_keyboard_height > 0);
    int32_t pad_top;
    if (s_keyboard_height) {
        pad_top = 12;
    } else if (os_ui_cutout_top() > 0) {
        pad_top = os_ui_cutout_top() + 16;
    } else {
        pad_top = 32;
    }
    lv_obj_set_style_pad_top(s_surface, pad_top, 0);
    lv_obj_set_style_pad_bottom(s_surface, s_keyboard_height ? 12 : 32, 0);
    lv_obj_set_style_pad_row(s_surface, s_keyboard_height ? 12 : 24, 0);
    lv_obj_set_size(s_nav, wide ? OS_ROW_MIN : LV_PCT(100), wide ? LV_PCT(100) : OS_ROW_MIN);
    lv_obj_set_flex_flow(s_nav, wide ? LV_FLEX_FLOW_COLUMN : LV_FLEX_FLOW_ROW);
    lv_obj_set_style_border_side(s_nav, wide ? LV_BORDER_SIDE_LEFT : LV_BORDER_SIDE_TOP, 0);
    lv_obj_set_size(s_back, wide ? LV_PCT(100) : LV_PCT(33), wide ? LV_PCT(33) : LV_PCT(100));
    lv_obj_set_flex_flow(s_body, wide ? LV_FLEX_FLOW_ROW : LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(s_intro, wide ? LV_PCT(42) : LV_PCT(100));
    lv_obj_set_height(s_intro, LV_SIZE_CONTENT);
    lv_obj_set_width(s_fields, wide ? 0 : LV_PCT(100));
    lv_obj_set_height(s_fields, wide ? LV_PCT(100) : 0);
    lv_obj_set_flex_grow(s_fields, 1);
    if (s_step == LANGUAGE) {
        for (uint32_t i = 0; i < lv_obj_get_child_count(s_fields); ++i) {
            lv_obj_set_width(lv_obj_get_child(s_fields, i), wide ? LV_PCT(30) : LV_PCT(48));
        }
    }
}

static void keyboard_layout(int32_t height)
{
    s_keyboard_height = height;
    layout(NULL);
}

static void rotate(lv_event_t *e)
{
    (void)e;
    os_input_hide();
    s_rotation = os_ui_rotation_applied() % 180 == 0 ? 90 : 0;
    os_ui_rotation_override(s_rotation);
}

static void error(int id)
{
    lv_label_set_text(s_error, W(id));
    lv_obj_set_hidden(s_error, false);
}

/* Parse in the selected zone and reject normalised dates and DST gaps. TZ is
 * restored before returning; the clock and RTC change only at final commit. */
static bool read_clock(void)
{
    int y;
    int m;
    int d;
    int hh;
    int mm;
    int end = 0;
    if (sscanf(s_date, "%d-%d-%d%n", &y, &m, &d, &end) != 3 || end != 10 ||
        sscanf(s_clock, "%d:%d%n", &hh, &mm, &end) != 2 || end != 5 || y < 2000 || y > 2099 || m < 1 ||
        m > 12 || d < 1 || d > 31 || hh < 0 || hh > 23 || mm < 0 || mm > 59) {
        return false;
    }
    char old[64];
    const char *tz = getenv("TZ");
    bool had_tz = tz != NULL;
    strlcpy(old, tz ? tz : "", sizeof(old));
    setenv("TZ", os_time_zone_posix(s_zone), 1);
    tzset();
    struct tm local = {
        .tm_year = y - 1900, .tm_mon = m - 1, .tm_mday = d, .tm_hour = hh, .tm_min = mm, .tm_isdst = -1};
    time_t epoch = mktime(&local);
    if (had_tz) {
        setenv("TZ", old, 1);
    } else {
        unsetenv("TZ");
    }
    tzset();
    if (epoch == (time_t)-1 || local.tm_year != y - 1900 || local.tm_mon != m - 1 || local.tm_mday != d ||
        local.tm_hour != hh || local.tm_min != mm) {
        return false;
    }
    s_manual_epoch = epoch;
    s_clock_entered = esp_timer_get_time();
    return true;
}

static void text_changed(lv_event_t *e)
{
    if (s_error) {
        lv_obj_set_hidden(s_error, true);
    }
    lv_obj_t *ta = lv_event_get_target(e);
    const char *text = lv_textarea_get_text(ta);
    if (ta == s_name_ta) {
        if (strlen(text) >= sizeof(s_draft_name)) {
            size_t n = sizeof(s_draft_name) - 1;
            while (((unsigned char)text[n] & 0xc0) == 0x80) {
                --n;
            }
            memcpy(s_draft_name, text, n);
            s_draft_name[n] = '\0';
            lv_textarea_set_text(ta, s_draft_name);
            return;
        }
        strlcpy(s_draft_name, text, sizeof(s_draft_name));
    }
    if (ta == s_date_ta) {
        strlcpy(s_date, text, sizeof(s_date));
    }
    if (ta == s_clock_ta) {
        strlcpy(s_clock, text, sizeof(s_clock));
    }
    if (ta == s_pin_ta && s_next) {
        if (strlen(text) == PIN_LEN) {
            lv_obj_remove_state(s_next, LV_STATE_DISABLED);
        } else {
            lv_obj_add_state(s_next, LV_STATE_DISABLED);
        }
    }
}

static lv_obj_t *field(lv_obj_t *p, const char *text, int max, bool number, bool password)
{
    lv_obj_t *ta = lv_textarea_create(p);
    lv_obj_set_size(ta, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_text_font(ta, &aether_font_26, 0);
    lv_textarea_set_one_line(ta, true);
    lv_obj_set_height(ta, OS_ROW_MIN);
    lv_textarea_set_max_length(ta, max);
    lv_textarea_set_password_mode(ta, password);
    lv_textarea_set_text(ta, text);
    if (number) {
        lv_textarea_set_accepted_chars(ta, "0123456789");
        os_input_bind_number(ta);
    } else {
        os_input_bind(ta);
    }
    lv_obj_add_event_cb(ta, text_changed, LV_EVENT_VALUE_CHANGED, NULL);
    return ta;
}

static void go_back(lv_event_t *e)
{
    (void)e;
    if (s_step == LOCK && s_pin_phase) {
        s_pin_phase--;
        show_step(LOCK);
    } else if (s_step == READY) {
        show_step(COMPASS);
    } else if (s_step > LANGUAGE) {
        show_step(s_step == COMPASS && board_sd_mounted() ? LOCK : s_step - 1);
    }
}

static void key_action(int key)
{
    if (key != BOARD_KEY_ESC) {
        return;
    }
    if (os_modal_is_open()) {
        os_modal_close();
    } else {
        go_back(NULL);
    }
}

static void finish_calibration(void *arg)
{
    (void)arg;
    if (s_active) {
        show_step(READY);
    }
}
static void calibrated(bool ok)
{
    s_calibrated = ok;
    lv_async_call(finish_calibration, NULL);
}
static void poll_card(void *arg)
{
    (void)arg;
    board_sd_poll();
    atomic_store(&s_card_busy, false);
    vTaskDelete(NULL);
}
static void check_card(lv_event_t *e)
{
    (void)e;
    if (board_sd_mounted()) {
        show_step(COMPASS);
    } else if (!atomic_exchange(&s_card_busy, true)) {
        /* Mount retries can wait on hardware. Only the worker touches the
         * driver; the LVGL timer reads the cached mounted flag. */
        if (xTaskCreate(poll_card, "setup_sd", 4096, NULL, 1, NULL) != pdPASS) {
            atomic_store(&s_card_busy, false);
        }
    }
}
static void card_tick(lv_timer_t *timer)
{
    (void)timer;
    if (s_active && s_step == CARD) {
        check_card(NULL);
    }
}
static void choose_pin(lv_event_t *e)
{
    s_use_pin = lv_event_get_user_data(e) != NULL;
    s_pin_phase = s_use_pin ? 1 : 0;
    memset(s_pin, 0, sizeof(s_pin));
    memset(s_first_pin, 0, sizeof(s_first_pin));
    if (s_use_pin) {
        show_step(LOCK);
    } else {
        show_step(board_sd_mounted() ? COMPASS : CARD);
    }
}
static void language_chosen(lv_event_t *e)
{
    os_i18n_preview_lang((os_lang_t)(uintptr_t)lv_event_get_user_data(e));
    show_step(LANGUAGE);
}
static void clock_choice(lv_event_t *e)
{
    s_manual = lv_dropdown_get_selected(lv_event_get_target(e)) == 1;
    show_step(CLOCK);
}
static void zone_choice(lv_event_t *e)
{
    s_zone = lv_dropdown_get_selected(lv_event_get_target(e));
}
static void skip_calibration(lv_event_t *e)
{
    (void)e;
    show_step(READY);
}

static void go_next(lv_event_t *e)
{
    (void)e;
    if (s_step == NAME && (!s_draft_name[0] || strspn(s_draft_name, " \t\r\n") == strlen(s_draft_name))) {
        error(W_NAME_ERROR);
        return;
    }
    if (s_step == CLOCK && s_manual && !read_clock()) {
        error(W_TIME_ERROR);
        return;
    }
    if (s_step == LOCK) {
        if (s_pin_phase) {
            const char *pin = lv_textarea_get_text(s_pin_ta);
            if (strlen(pin) != PIN_LEN) {
                error(W_PIN_LENGTH);
                return;
            }
            if (s_pin_phase == 1) {
                strlcpy(s_first_pin, pin, sizeof(s_first_pin));
                s_pin_phase = 2;
                show_step(LOCK);
                return;
            }
            if (strcmp(pin, s_first_pin) != 0) {
                error(W_PIN_ERROR);
                return;
            }
            strlcpy(s_pin, pin, sizeof(s_pin));
            memset(s_first_pin, 0, sizeof(s_first_pin));
            s_pin_phase = 0;
        }
        show_step(board_sd_mounted() ? COMPASS : CARD);
        return;
    }
    if (s_step == COMPASS) {
        os_magcal_open(calibrated, true);
        return;
    }
    if (s_step == READY) {
        if (atomic_load(&s_card_busy)) {
            error(W_SD_CHECK);
            return;
        }
        if (!save_prefs()) {
            error(W_SAVE_ERROR);
            return;
        }
        strlcpy(s_name, s_draft_name, sizeof(s_name));
        memset(s_pin, 0, sizeof(s_pin));
        memset(s_first_pin, 0, sizeof(s_first_pin));
        s_active = false;
        os_input_hide();
        os_input_set_kb_cb(NULL);
        os_input_set_key_action_cb(NULL);
        lv_obj_remove_event_cb(lv_screen_active(), layout);
        os_ui_set_rotation_mode(s_rotation);
        os_ui_set_keyboard_landscape(s_rotation == 90);
        os_ui_keyboard_landscape_apply(board_keyboard_attached());
        os_ui_rotation_override_clear();
        os_power_wake_unlock();
        if (s_done) {
            s_done();
        }
        return;
    }
    show_step(s_step + 1);
}

static lv_obj_t *group(lv_obj_t *parent, const char *caption, bool half)
{
    lv_obj_t *g = box(parent, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(g, half ? LV_PCT(48) : LV_PCT(100));
    lv_obj_set_style_pad_row(g, 8, 0);
    label(g, caption, &aether_font_20, OS_C_DIM);
    return g;
}

static lv_obj_t *dropdown(lv_obj_t *p, const char *options, int selected, lv_event_cb_t cb)
{
    lv_obj_t *dd = lv_dropdown_create(p);
    lv_obj_set_size(dd, LV_PCT(100), OS_ROW_MIN);
    lv_obj_set_style_text_font(dd, &aether_font_26, 0);
    lv_dropdown_set_options(dd, options);
    lv_dropdown_set_selected(dd, selected);
    lv_obj_t *list = lv_dropdown_get_list(dd);
    lv_obj_set_style_text_font(list, &aether_font_26, 0);
    lv_obj_set_style_text_font(list, &aether_font_26, LV_PART_SELECTED);
    lv_obj_set_style_text_line_space(list, OS_ROW_MIN - aether_font_26.line_height, 0);
    lv_obj_set_style_text_line_space(list, OS_ROW_MIN - aether_font_26.line_height, LV_PART_SELECTED);
    lv_obj_add_event_cb(dd, cb, LV_EVENT_VALUE_CHANGED, NULL);
    return dd;
}

/* The band's header: the brand, the step counter and the rotation button. */
static void step_header(lv_obj_t *scr, step_t step)
{
    s_band = box(scr, LV_FLEX_FLOW_COLUMN);
    s_surface = box(s_band, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(s_surface, 32, 0);
    lv_obj_set_style_pad_row(s_surface, 24, 0);
    s_header = box(s_surface, LV_FLEX_FLOW_ROW);
    lv_obj_set_overflow_visible(s_header, true);
    lv_obj_add_event_cb(s_header, header_reach, LV_EVENT_REFR_EXT_DRAW_SIZE, NULL);
    lv_obj_refresh_ext_draw_size(s_header);
    lv_obj_set_flex_align(s_header, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *brand = label(s_header, "Aether", &aether_font_26, OS_C_TEXT);
    lv_obj_set_width(brand, 0);
    lv_obj_set_flex_grow(brand, 1);
    s_counter = label(s_header, "", &aether_font_20, OS_C_DIM);
    lv_obj_set_width(s_counter, LV_SIZE_CONTENT);
    lv_obj_t *rotation = button(s_header, AETHER_SYM_ROTATE, rotate, false);
    lv_obj_set_size(rotation, 48, 48);
    lv_obj_set_ext_click_area(rotation, 24);
    lv_obj_set_style_text_font(lv_obj_get_child(rotation, 0), &aether_icons_28, 0);
    int index = step + 1 - (step > CARD && board_sd_mounted() ? 1 : 0);
    if (step == READY) {
        lv_label_set_text(s_counter, W(W_READY));
    } else {
        lv_label_set_text_fmt(s_counter, W(W_STEP), index, board_sd_mounted() ? 5 : 6);
    }
}
static void language_fields(void)
{
    for (int i = 0; i < OS_LANG_COUNT; ++i) {
        lv_obj_t *b = button(s_fields, OS_LANG_LABELS[i], language_chosen, i == (int)os_i18n_lang());
        lv_obj_set_width(b, LV_PCT(48));
        lv_obj_remove_event_cb(b, language_chosen);
        lv_obj_add_event_cb(b, language_chosen, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
    }
}
static void clock_fields(void)
{
    char opts[512] = "";
    for (int i = 0; i < os_time_zone_count(); ++i) {
        if (i) {
            strlcat(opts, "\n", sizeof(opts));
        }
        strlcat(opts, os_time_zone_label(i), sizeof(opts));
    }
    dropdown(group(s_fields, W(W_ZONE), true), opts, s_zone, zone_choice);
    char modes[256];
    snprintf(modes, sizeof(modes), "%s\n%s", W(W_AUTO), W(W_MANUAL));
    dropdown(group(s_fields, W(W_CLOCK), true), modes, s_manual ? 1 : 0, clock_choice);
    if (s_manual) {
        s_date_ta = field(group(s_fields, W(W_DATE), true), s_date, 10, false, false);
        lv_textarea_set_accepted_chars(s_date_ta, "0123456789-");
        s_clock_ta = field(group(s_fields, W(W_CLOCK_FORMAT), true), s_clock, 5, false, false);
        lv_textarea_set_accepted_chars(s_clock_ta, "0123456789:");
    } else {
        label(s_fields, W(os_time_is_set() ? W_CLOCK_VALID : W_WAIT), &aether_font_26, OS_C_DIM);
    }
}
static void lock_fields(void)
{
    if (s_pin_phase) {
        s_pin_ta = field(s_fields, "", PIN_LEN, true, true);
        lv_textarea_set_placeholder_text(s_pin_ta, W(W_PIN_LENGTH));
    } else {
        lv_obj_t *b = button(s_fields, W(W_PIN), choose_pin, true);
        lv_obj_remove_event_cb(b, choose_pin);
        lv_obj_add_event_cb(b, choose_pin, LV_EVENT_CLICKED, (void *)1);
        button(s_fields, W(W_PIN_SKIP), choose_pin, false);
    }
}
static void compass_fields(void)
{
    lv_obj_t *ring = lv_obj_create(s_fields);
    lv_obj_remove_style_all(ring);
    lv_obj_set_size(ring, 280, 280);
    lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(ring, 14, 0);
    lv_obj_set_style_border_color(ring, lv_color_hex(OS_C_OFF), 0);
    lv_obj_set_clickable(ring, false);
    lv_obj_t *glyph = label(ring, AETHER_SYM_COMPASS, &aether_icons_40, OS_C_LINK);
    lv_obj_set_width(glyph, LV_SIZE_CONTENT);
    lv_obj_center(glyph);
}
static void step_fields(step_t step)
{
    switch (step) {
    case LANGUAGE:
        language_fields();
        break;
    case NAME:
        s_name_ta = field(s_fields, s_draft_name, 31, false, false);
        os_input_set_autocap(s_name_ta, true);
        label(s_fields, W(W_NAME_LIMIT), &aether_font_20, OS_C_DIM);
        break;
    case CLOCK:
        clock_fields();
        break;
    case LOCK:
        lock_fields();
        break;
    case CARD:
        label(s_fields, W(W_SD_MISSING), &aether_font_32, OS_C_TEXT);
        button(s_fields, W(W_SD_CHECK), check_card, false);
        s_card_timer = lv_timer_create(card_tick, 1000, NULL);
        break;
    case COMPASS:
        compass_fields();
        break;
    case READY:
        label(s_fields, s_draft_name, &aether_font_32, OS_C_TEXT);
        label(s_fields, os_time_zone_label(s_zone), &aether_font_26, OS_C_DIM);
        label(s_fields, W(s_use_pin ? W_PIN : W_PIN_SKIP), &aether_font_26, OS_C_DIM);
        label(s_fields, W(s_calibrated ? W_CALIBRATED : W_CAL_LATER), &aether_font_26, OS_C_DIM);
        break;
    default:
        break;
    }
}
static int next_label(step_t step)
{
    switch (step) {
    case READY:
        return W_FINISH;
    case COMPASS:
        return W_CALIBRATE;
    case CARD:
        return W_SD_SKIP;
    default:
        return W_NEXT;
    }
}
/* The bottom bar and its Back button, off on the first step. */
static void step_nav(step_t step)
{
    s_nav = box(s_band, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_bg_color(s_nav, lv_color_hex(os_ui_color_bg()), 0);
    lv_obj_set_style_bg_opa(s_nav, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_nav, lv_color_hex(OS_C_BTN), 0);
    lv_obj_set_style_border_width(s_nav, 1, 0);
    lv_obj_set_style_pad_gap(s_nav, 0, 0);
    lv_obj_set_flex_align(s_nav, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_back = button(s_nav, AETHER_SYM_BACK, go_back, false);
    lv_obj_set_style_bg_opa(s_back, LV_OPA_TRANSP, 0);
    lv_obj_set_style_radius(s_back, 0, 0);
    lv_obj_set_style_shadow_width(s_back, 0, 0);
    lv_obj_set_style_min_height(s_back, OS_ROW_MIN, 0);
    lv_obj_set_style_pad_all(s_back, 0, 0);
    lv_obj_t *arrow = lv_obj_get_child(s_back, 0);
    lv_obj_set_style_text_font(arrow, &aether_icons_28, 0);
    lv_obj_set_style_text_color(arrow, lv_color_hex(OS_C_TEXT), 0);
    if (step == LANGUAGE) {
        lv_obj_add_state(s_back, LV_STATE_DISABLED);
    }
}
static void show_step(step_t step)
{
    os_input_hide();
    if (s_card_timer) {
        lv_timer_delete(s_card_timer);
        s_card_timer = NULL;
    }
    if (step == CARD && board_sd_mounted()) {
        step = COMPASS;
    }
    s_step = step;
    s_body = NULL;
    s_nav = NULL;
    s_name_ta = s_pin_ta = s_date_ta = s_clock_ta = NULL;
    s_next = NULL;
    s_error = NULL;
    lv_obj_t *scr = lv_screen_active();
    os_input_set_view(scr);
    lv_obj_clean(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(os_ui_color_bg()), 0);
    lv_obj_set_style_text_font(scr, &aether_font_26, 0);
    lv_obj_set_style_pad_all(scr, 0, 0);
    lv_obj_set_style_pad_gap(scr, 0, 0);
    lv_obj_set_scrollable(scr, false);
    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(scr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    step_header(scr, step);
    s_body = box(s_surface, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_height(s_body, 0);
    lv_obj_set_flex_grow(s_body, 1);
    lv_obj_set_style_pad_column(s_body, 32, 0);
    s_intro = box(s_body, LV_FLEX_FLOW_COLUMN);
    s_fields = box(s_body, LV_FLEX_FLOW_ROW_WRAP);
    if (step == COMPASS) {
        lv_obj_set_flex_flow(s_fields, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(s_fields, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    }
    lv_obj_set_scrollable(s_fields, true);
    lv_obj_set_scroll_dir(s_fields, LV_DIR_VER);
    const int titles[] = {W_LANG, W_NAME, W_TIME, W_LOCK, W_SD, W_COMPASS, W_READY};
    const int descriptions[] = {
        W_LANG_SUB, W_NAME_SUB, W_TIME_SUB, W_LOCK_SUB, W_SD_SUB, W_COMPASS_SUB, W_READY_SUB};
    int title_id = titles[step];
    int desc_id = descriptions[step];
    if (step == LOCK && s_pin_phase) {
        title_id = s_pin_phase == 1 ? W_PIN : W_PIN_CONFIRM;
        desc_id = s_pin_phase == 1 ? W_PIN_SUB : W_PIN_AGAIN;
    }
    label(s_intro, W(title_id), &aether_font_32, OS_C_TEXT);
    label(s_intro, W(desc_id), &aether_font_26, OS_C_DIM);
    step_fields(step);
    s_error = label(s_surface, "", &aether_font_20, OS_C_BAD);
    lv_obj_set_hidden(s_error, true);
    s_actions = box(s_surface, LV_FLEX_FLOW_ROW);
    if (step == COMPASS) {
        lv_obj_t *skip = button(s_actions, W(W_SKIP), skip_calibration, false);
        lv_obj_set_width(skip, LV_PCT(36));
    }
    s_next = button(s_actions, W(next_label(step)), go_next, true);
    lv_obj_set_width(s_next, 0);
    lv_obj_set_flex_grow(s_next, 1);
    if (step == LOCK && s_pin_phase) {
        lv_obj_add_state(s_next, LV_STATE_DISABLED);
    }
    if (step == LOCK && !s_pin_phase) {
        lv_obj_set_hidden(s_next, true);
    }
    step_nav(step);
    layout(NULL);
    os_input_set_kb_cb(keyboard_layout);
}

/* Splash helpers share the same panel-safe background as the wizard. */
static lv_obj_t *page(lv_flex_align_t align)
{
    lv_obj_t *scr = lv_screen_active();
    os_input_set_view(scr);
    lv_obj_clean(scr);
    lv_obj_set_style_bg_color(scr, lv_color_hex(os_ui_color_bg()), 0);
    lv_obj_set_style_pad_all(scr, 32, 0);
    lv_obj_set_style_pad_top(scr, os_ui_cutout_top() > 0 ? os_ui_cutout_top() : 32, 0);
    lv_obj_set_style_pad_row(scr, 24, 0);
    lv_obj_set_scrollable(scr, false);
    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(scr, align, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return scr;
}

/* --- splash: the Aether mark, drawn as pure shapes (rings + a monoline Æ)
 *     so it needs no font/text glyph on the device. Coords are in a 120x120 box. */

static lv_obj_t *logo_ring(lv_obj_t *p, int d, lv_opa_t opa)
{
    lv_obj_t *r = lv_obj_create(p);
    lv_obj_set_size(r, d, d);
    lv_obj_center(r);
    lv_obj_set_style_radius(r, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(r, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(r, 4, LV_PART_MAIN);
    lv_obj_set_style_border_color(r, lv_color_hex(OS_C_LINK), LV_PART_MAIN);
    lv_obj_set_style_border_opa(r, opa, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(r, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(r, false);
    lv_obj_set_clickable(r, false);
    return r;
}

/* Æ as four monoline strokes: the A leg + shared stem, then the E's three bars
 * (its middle bar doubles as the A crossbar). */
static const lv_point_precise_t AE_A[] = {{46, 80}, {58, 42}, {58, 80}};
static const lv_point_precise_t AE_TOP[] = {{58, 42}, {74, 42}};
static const lv_point_precise_t AE_MID[] = {{51, 61}, {72, 61}};
static const lv_point_precise_t AE_BOT[] = {{58, 80}, {74, 80}};

static void logo_stroke(lv_obj_t *p, const lv_point_precise_t *pts, uint32_t n)
{
    lv_obj_t *l = lv_line_create(p);
    lv_line_set_points(l, pts, n);
    lv_obj_set_pos(l, 0, 0);
    lv_obj_set_style_line_width(l, 4, LV_PART_MAIN);
    lv_obj_set_style_line_color(l, lv_color_hex(OS_C_LINK), LV_PART_MAIN);
    lv_obj_set_style_line_rounded(l, true, LV_PART_MAIN);
}

static void build_logo(lv_obj_t *parent)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_set_size(box, 120, 120);
    lv_obj_set_style_bg_opa(box, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(box, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(box, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(box, false);

    logo_ring(box, 104, 77);
    logo_ring(box, 80, 140);
    logo_ring(box, 56, 230);
    logo_stroke(box, AE_A, 3);
    logo_stroke(box, AE_TOP, 2);
    logo_stroke(box, AE_MID, 2);
    logo_stroke(box, AE_BOT, 2);
}

static void splash_done_cb(lv_timer_t *t)
{
    lv_timer_delete(t);
    if (first_boot_done()) {
        load_prefs();
        if (s_done) {
            s_done();
        }
    } else {
        s_active = true;
        os_power_wake_lock();
        os_input_set_key_action_cb(key_action);
        os_i18n_preview_lang(OS_LANG_EN);
        s_rotation = os_ui_rotation_applied() % 180 == 0 ? 0 : 90;
        os_ui_rotation_override(s_rotation);
        show_step(LANGUAGE);
        lv_obj_add_event_cb(lv_screen_active(), layout, LV_EVENT_SIZE_CHANGED, NULL);
    }
}

void os_setup_start(void (*done)(void))
{
    s_done = done;
    s_step = LANGUAGE;
    s_active = false;
    s_use_pin = s_manual = s_calibrated = false;
    s_pin_phase = s_zone = 0;
    memset(s_pin, 0, sizeof(s_pin));
    memset(s_first_pin, 0, sizeof(s_first_pin));
    strlcpy(s_draft_name, DEFAULT_NAME, sizeof(s_draft_name));
    time_t now = time(NULL);
    struct tm local;
    gmtime_r(&now, &local);
    if (local.tm_year < 100 || local.tm_year > 199) {
        local = (struct tm){.tm_year = 126, .tm_mon = 0, .tm_mday = 1};
    }
    strftime(s_date, sizeof(s_date), "%Y-%m-%d", &local);
    strftime(s_clock, sizeof(s_clock), "%H:%M", &local);

    /* Built from the caller's task, so guard the LVGL access. */
    os_ui_lock();
    lv_obj_t *scr = page(LV_FLEX_ALIGN_CENTER);

    build_logo(scr);

    lv_obj_t *name = lv_label_create(scr);
    lv_label_set_text(name, "Aether");
    lv_obj_set_style_text_color(name, lv_color_hex(OS_C_WHITE), LV_PART_MAIN);
    lv_obj_set_style_text_font(name, &aether_display_28, LV_PART_MAIN);

    lv_obj_t *spin = lv_spinner_create(scr);
    lv_obj_set_size(spin, 52, 52);   /* 28 was lost on a 540 px-wide panel */
    lv_spinner_set_anim_params(spin, 900, 200);

    lv_timer_create(splash_done_cb, SPLASH_MS, NULL);
    os_ui_unlock();
}
