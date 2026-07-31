#include "aether_font.h"
#include "os_lock.h"

#include <string.h>
#include <time.h>

#include "lvgl.h"
#include "nvs.h"
#include "os_i18n.h"
#include "os_power.h"
#include "os_setup.h"
#include "os_time.h"
#include "os_ui.h"

#define PIN_MAX 8

enum { L_ENTER_PIN, L_SWIPE, L_COUNT };
static const char *const STR[OS_LANG_COUNT][L_COUNT] = {
    [OS_LANG_EN] = {[L_ENTER_PIN] = "Enter PIN", [L_SWIPE] = "Swipe up to unlock"},
    [OS_LANG_ES] = {[L_ENTER_PIN] = "Introduce el PIN", [L_SWIPE] = "Desliza para desbloquear"},
    [OS_LANG_FR] = {[L_ENTER_PIN] = "Saisir le PIN", [L_SWIPE] = "Glissez pour déverrouiller"},
    [OS_LANG_DE] = {[L_ENTER_PIN] = "PIN eingeben", [L_SWIPE] = "Zum Entsperren wischen"},
    [OS_LANG_IT] = {[L_ENTER_PIN] = "Inserisci il PIN", [L_SWIPE] = "Scorri per sbloccare"},
    [OS_LANG_PT] = {[L_ENTER_PIN] = "Introduza o PIN", [L_SWIPE] = "Deslize para desbloquear"},
};
static const char *L(int id)
{
    const char *s = STR[os_i18n_lang()][id];
    return s ? s : STR[OS_LANG_EN][id];
}

static bool        s_enabled;
static char        s_pin[PIN_MAX + 1];
static bool        s_locked;

static lv_obj_t   *s_overlay;
static lv_obj_t   *s_clock;
static lv_obj_t   *s_date;
static lv_timer_t *s_timer;
static lv_obj_t   *s_dots[PIN_MAX];
static int         s_dot_count;
static char        s_entry[PIN_MAX + 1];
static int         s_entry_len;

/* --- persistence --- */

static void save(void)
{
    nvs_handle_t h;
    if (nvs_open("lock", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "en", s_enabled ? 1 : 0);
        nvs_set_str(h, "pin", s_pin);
        nvs_commit(h);
        nvs_close(h);
    }
}

/* --- lock screen UI --- */

static void tick_cb(lv_timer_t *t)
{
    (void)t;
    if (s_clock == NULL) return;
    char b[24];
    os_time_clock(b, sizeof(b));
    lv_label_set_text(s_clock, b);
    os_time_date(b, sizeof(b));
    lv_label_set_text(s_date, b);
}

static void refresh_dots(void)
{
    for (int i = 0; i < s_dot_count; i++) {
        lv_obj_set_style_bg_color(s_dots[i],
            lv_color_hex(i < s_entry_len ? 0xffffff : 0x30363d), LV_PART_MAIN);
    }
}

static void digit_cb(lv_event_t *e)
{
    const char *d = (const char *)lv_event_get_user_data(e);
    int pin_len = (int)strlen(s_pin);
    if (s_entry_len < pin_len && s_entry_len < PIN_MAX) {
        s_entry[s_entry_len++] = d[0];
        s_entry[s_entry_len] = '\0';
        refresh_dots();
        if (s_entry_len == pin_len) {
            if (strcmp(s_entry, s_pin) == 0) {
                os_lock_unlock();
            } else {
                s_entry_len = 0;
                s_entry[0] = '\0';
                refresh_dots();
            }
        }
    }
}

static void del_cb(lv_event_t *e)
{
    (void)e;
    if (s_entry_len > 0) {
        s_entry[--s_entry_len] = '\0';
        refresh_dots();
    }
}

static void overlay_gesture_cb(lv_event_t *e)
{
    (void)e;
    if (s_pin[0] == '\0' &&
        lv_indev_get_gesture_dir(lv_indev_active()) == LV_DIR_TOP) {
        os_lock_unlock();
    }
}

static void build_keypad(lv_obj_t *parent)
{
    lv_obj_t *dots = lv_obj_create(parent);
    lv_obj_set_size(dots, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(dots, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(dots, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(dots, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(dots, 12, LV_PART_MAIN);
    lv_obj_set_flex_flow(dots, LV_FLEX_FLOW_ROW);
    lv_obj_remove_flag(dots, LV_OBJ_FLAG_SCROLLABLE);
    s_dot_count = (int)strlen(s_pin);
    for (int i = 0; i < s_dot_count && i < PIN_MAX; i++) {
        lv_obj_t *d = lv_obj_create(dots);
        lv_obj_set_size(d, 12, 12);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_bg_color(d, lv_color_hex(0x30363d), LV_PART_MAIN);
        lv_obj_set_style_border_width(d, 0, LV_PART_MAIN);
        lv_obj_remove_flag(d, LV_OBJ_FLAG_CLICKABLE);
        s_dots[i] = d;
    }

    static const char *DIGITS[] = {"1","2","3","4","5","6","7","8","9"};
    lv_obj_t *grid = lv_obj_create(parent);
    lv_obj_set_size(grid, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(grid, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(grid, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(grid, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(grid, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_column(grid, 14, LV_PART_MAIN);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_width(grid, 200);
    lv_obj_set_flex_align(grid, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(grid, LV_OBJ_FLAG_SCROLLABLE);

    for (int i = 0; i < 11; i++) {
        lv_obj_t *b = lv_button_create(grid);
        lv_obj_set_size(b, 52, 52);
        lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_bg_color(b, lv_color_hex(0x21262d), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
        lv_obj_t *l = lv_label_create(b);
        if (i < 9) {
            lv_label_set_text(l, DIGITS[i]);
            lv_obj_add_event_cb(b, digit_cb, LV_EVENT_CLICKED, (void *)DIGITS[i]);
        } else if (i == 9) {
            lv_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN);  /* spacer under 8 */
        } else {
            lv_label_set_text(l, "0");
            lv_obj_add_event_cb(b, digit_cb, LV_EVENT_CLICKED, (void *)"0");
        }
        lv_obj_center(l);
    }
    /* Delete key after 0. */
    lv_obj_t *del = lv_button_create(grid);
    lv_obj_set_size(del, 52, 52);
    lv_obj_set_style_radius(del, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(del, lv_color_hex(0x21262d), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(del, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(del, del_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *dl = lv_label_create(del);
    lv_label_set_text(dl, LV_SYMBOL_BACKSPACE);
    lv_obj_center(dl);
}

static void show(void)
{
    if (s_overlay != NULL) return;

    s_overlay = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_overlay, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_overlay, lv_color_hex(0x101826), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_overlay, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_overlay, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_overlay, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_overlay, 24, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_overlay, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_overlay, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(s_overlay, 8, LV_PART_MAIN);
    lv_obj_remove_flag(s_overlay, LV_OBJ_FLAG_SCROLLABLE);
    /* LVGL walks UP from the pressed object while LV_OBJ_FLAG_GESTURE_BUBBLE is
     * set, and that flag is on by default for everything with a parent -- so a
     * gesture is delivered to the top-most ancestor, i.e. the layer, and never
     * to a handler sitting on a child. Clearing the flag here makes the walk
     * stop on this object, which is the only way it hears the swipe. */
    lv_obj_remove_flag(s_overlay, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(s_overlay, overlay_gesture_cb, LV_EVENT_GESTURE, NULL);

    s_clock = lv_label_create(s_overlay);
    lv_obj_set_style_text_color(s_clock, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_clock, &aether_display_48, LV_PART_MAIN);
    s_date = lv_label_create(s_overlay);
    lv_obj_set_style_text_color(s_date, lv_color_hex(0x9aa4b2), LV_PART_MAIN);
    /* Localized: the date carries weekday and month names. */
    lv_obj_set_style_text_font(s_date, &aether_font_16, LV_PART_MAIN);

    s_entry_len = 0;
    s_entry[0] = '\0';
    if (s_pin[0] != '\0') {
        lv_obj_t *hint = lv_label_create(s_overlay);
        lv_label_set_text(hint, L(L_ENTER_PIN));
        lv_obj_set_style_text_color(hint, lv_color_hex(0x7d8590), LV_PART_MAIN);
        lv_obj_set_style_pad_top(hint, 12, LV_PART_MAIN);
        build_keypad(s_overlay);
    } else {
        lv_obj_t *hint = lv_label_create(s_overlay);
        lv_label_set_text_fmt(hint, LV_SYMBOL_UP "  %s", L(L_SWIPE));
        lv_obj_set_style_text_color(hint, lv_color_hex(0x7d8590), LV_PART_MAIN);
        lv_obj_set_style_pad_top(hint, 24, LV_PART_MAIN);
    }

    s_timer = lv_timer_create(tick_cb, 1000, NULL);
    tick_cb(NULL);
    s_locked = true;
}

static void hide(void)
{
    if (s_timer != NULL) { lv_timer_delete(s_timer); s_timer = NULL; }
    if (s_overlay != NULL) { lv_obj_delete(s_overlay); s_overlay = NULL; }
    s_clock = s_date = NULL;
    s_dot_count = 0;
    s_locked = false;
}

/* --- public API --- */

void os_lock_lock(void)
{
    if (!s_enabled) return;
    os_ui_lock();
    show();
    os_ui_unlock();
}

void os_lock_unlock(void)
{
    os_ui_lock();
    hide();
    os_ui_unlock();
}

bool os_lock_is_locked(void) { return s_locked; }
bool os_lock_enabled(void) { return s_enabled; }
bool os_lock_has_pin(void) { return s_pin[0] != '\0'; }

void os_lock_set_enabled(bool enabled)
{
    s_enabled = enabled;
    save();
    /* Turning it ON used to lock immediately, which threw the user out of
     * Settings the instant they flipped the switch. It takes effect the next
     * time the screen goes off, which is what "lock screen" means. Turning it
     * OFF does take effect now -- otherwise a lock screen could be left up
     * that nothing would dismiss. */
    if (!enabled) os_lock_unlock();
}

bool os_lock_check_pin(const char *pin)
{
    if (!s_pin[0]) return true;                 /* no PIN set: nothing to check */
    return pin && strcmp(pin, s_pin) == 0;
}

void os_lock_set_pin(const char *pin)
{
    if (pin == NULL) pin = "";
    strlcpy(s_pin, pin, sizeof(s_pin));
    save();
}

void os_lock_init(void)
{
    nvs_handle_t h;
    bool have_en = false;
    if (nvs_open("lock", NVS_READONLY, &h) == ESP_OK) {
        int32_t en = 0;
        if (nvs_get_i32(h, "en", &en) == ESP_OK) { s_enabled = en != 0; have_en = true; }
        size_t len = sizeof(s_pin);
        nvs_get_str(h, "pin", s_pin, &len);
        nvs_close(h);
    }
    if (!have_en) {                       /* first run: take the first-boot choice */
        s_enabled = os_setup_lock_enabled();
        save();
    }

    os_power_set_wake_cb(os_lock_lock);
    if (s_enabled) os_lock_lock();
}
