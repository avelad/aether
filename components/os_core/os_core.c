#include "os_core.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "board.h"
#include "os_input.h"
#include "os_notify.h"
#include "os_ui.h"

#define OS_MAX_APPS 32

static const os_app_t *s_apps[OS_MAX_APPS];
static int             s_app_count;
static const os_app_t *s_current;

static lv_obj_t *s_content;
static lv_obj_t *s_title;
static lv_obj_t *s_back;
static lv_obj_t *s_time;
static lv_obj_t *s_batt;
static lv_obj_t *s_unread_dot;

void os_app_register(const os_app_t *app)
{
    if (app != NULL && s_app_count < OS_MAX_APPS) s_apps[s_app_count++] = app;
}

int os_app_count(void) { return s_app_count; }

const os_app_t *os_app_at(int index)
{
    return (index >= 0 && index < s_app_count) ? s_apps[index] : NULL;
}

const os_app_t *os_app_find(const char *id)
{
    for (int i = 0; i < s_app_count; i++) {
        if (strcmp(s_apps[i]->id, id) == 0) return s_apps[i];
    }
    return NULL;
}

static void back_event_cb(lv_event_t *e) { (void)e; os_app_home(); }

void os_app_open(const char *id)
{
    const os_app_t *next = os_app_find(id);
    if (next == NULL) return;

    if (s_current != NULL && s_current->on_destroy != NULL) s_current->on_destroy();
    lv_obj_clean(s_content);
    s_current = next;

    lv_label_set_text(s_title, next->name());
    if (strcmp(id, "launcher") == 0) lv_obj_add_flag(s_back, LV_OBJ_FLAG_HIDDEN);
    else                             lv_obj_remove_flag(s_back, LV_OBJ_FLAG_HIDDEN);

    if (next->on_create != NULL) next->on_create(s_content);
}

void os_app_home(void) { os_app_open("launcher"); }

void os_app_reload(void)
{
    if (s_current != NULL) os_app_open(s_current->id);
}

/* --- notification provider: resolve an app's look + open it --- */

static const char *notif_icon(const char *id)
{
    const os_app_t *a = os_app_find(id);
    return a ? a->icon : NULL;
}
static uint32_t notif_color(const char *id)
{
    const os_app_t *a = os_app_find(id);
    return (a && a->color) ? a->color : 0x30363d;
}
static const char *notif_name(const char *id)
{
    const os_app_t *a = os_app_find(id);
    return a ? a->name() : id;
}
static const os_notify_provider_t PROVIDER = {
    notif_icon, notif_color, notif_name, os_app_open,
};

/* --- status bar --- */

static void statusbar_cb(lv_event_t *e) { (void)e; os_notify_open_shade(); }

static void gesture_cb(lv_event_t *e)
{
    (void)e;
    if (lv_indev_get_gesture_dir(lv_indev_active()) == LV_DIR_BOTTOM) {
        os_notify_open_shade();
    }
}

static void status_tick(lv_timer_t *t)
{
    (void)t;
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char b[16];
    strftime(b, sizeof(b), "%H:%M", &tm);
    lv_label_set_text(s_time, b);

    int bat = board_battery_percent();
    if (bat >= 0) { snprintf(b, sizeof(b), "%d%%", bat); lv_label_set_text(s_batt, b); }
    else          { lv_label_set_text(s_batt, LV_SYMBOL_BATTERY_FULL); }

    if (os_notify_unread() > 0) lv_obj_remove_flag(s_unread_dot, LV_OBJ_FLAG_HIDDEN);
    else                        lv_obj_add_flag(s_unread_dot, LV_OBJ_FLAG_HIDDEN);
}

static lv_obj_t *bare_row(lv_obj_t *parent, int h, uint32_t bg)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_size(o, LV_PCT(100), h);
    lv_obj_set_style_radius(o, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(o, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(o, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_pad_hor(o, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(o, 0, LV_PART_MAIN);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

void os_core_start(void)
{
    os_ui_lock();

    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x0e1116), LV_PART_MAIN);
    lv_obj_set_style_pad_all(scr, 0, LV_PART_MAIN);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
    lv_obj_add_event_cb(scr, gesture_cb, LV_EVENT_GESTURE, NULL);

    /* Status bar: time (left) + unread dot + battery (right). */
    lv_obj_t *sb = bare_row(scr, 28, 0x0b0e12);
    lv_obj_set_flex_flow(sb, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(sb, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_add_event_cb(sb, statusbar_cb, LV_EVENT_CLICKED, NULL);

    s_time = lv_label_create(sb);
    lv_obj_set_style_text_color(s_time, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    lv_label_set_text(s_time, "--:--");

    lv_obj_t *right = lv_obj_create(sb);
    lv_obj_set_size(right, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(right, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(right, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(right, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(right, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(right, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(right, 6, LV_PART_MAIN);
    lv_obj_remove_flag(right, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(right, LV_OBJ_FLAG_SCROLLABLE);

    s_unread_dot = lv_obj_create(right);
    lv_obj_set_size(s_unread_dot, 8, 8);
    lv_obj_set_style_radius(s_unread_dot, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_unread_dot, lv_color_hex(0xe5484d), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_unread_dot, 0, LV_PART_MAIN);
    lv_obj_add_flag(s_unread_dot, LV_OBJ_FLAG_HIDDEN);

    s_batt = lv_label_create(right);
    lv_obj_set_style_text_color(s_batt, lv_color_hex(0xe6edf3), LV_PART_MAIN);
    lv_label_set_text(s_batt, LV_SYMBOL_BATTERY_FULL);

    /* Nav bar: back (left) + title (centre). */
    lv_obj_t *bar = bare_row(scr, 48, 0x161b22);
    s_back = lv_button_create(bar);
    lv_obj_align(s_back, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_add_event_cb(s_back, back_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *back_lbl = lv_label_create(s_back);
    lv_label_set_text(back_lbl, LV_SYMBOL_LEFT);

    s_title = lv_label_create(bar);
    lv_obj_set_style_text_color(s_title, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_center(s_title);

    /* Content fills the rest. */
    s_content = lv_obj_create(scr);
    lv_obj_set_width(s_content, LV_PCT(100));
    lv_obj_set_flex_grow(s_content, 1);
    lv_obj_set_style_radius(s_content, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_content, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_content, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_content, 0, LV_PART_MAIN);
    lv_obj_remove_flag(s_content, LV_OBJ_FLAG_SCROLLABLE);

    os_notify_set_provider(&PROVIDER);
    os_input_init();
    os_app_open("launcher");

    lv_timer_create(status_tick, 1000, NULL);
    status_tick(NULL);

    os_ui_unlock();
}
