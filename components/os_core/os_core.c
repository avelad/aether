#include "os_core.h"

#include <string.h>

#include "os_i18n.h"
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

void os_app_register(const os_app_t *app)
{
    if (app != NULL && s_app_count < OS_MAX_APPS) {
        s_apps[s_app_count++] = app;
    }
}

int os_app_count(void) { return s_app_count; }

const os_app_t *os_app_at(int index)
{
    return (index >= 0 && index < s_app_count) ? s_apps[index] : NULL;
}

static void back_event_cb(lv_event_t *e)
{
    (void)e;
    os_app_home();
}

void os_app_open(const char *id)
{
    const os_app_t *next = NULL;
    for (int i = 0; i < s_app_count; i++) {
        if (strcmp(s_apps[i]->id, id) == 0) { next = s_apps[i]; break; }
    }
    if (next == NULL) return;

    if (s_current != NULL && s_current->on_destroy != NULL) {
        s_current->on_destroy();
    }
    lv_obj_clean(s_content);
    s_current = next;

    lv_label_set_text(s_title, os_tr(next->name));
    if (strcmp(id, "launcher") == 0) {
        lv_obj_add_flag(s_back, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_remove_flag(s_back, LV_OBJ_FLAG_HIDDEN);
    }

    if (next->on_create != NULL) next->on_create(s_content);
}

void os_app_home(void) { os_app_open("launcher"); }

void os_app_reload(void)
{
    if (s_current != NULL) os_app_open(s_current->id);
}

void os_core_start(void)
{
    os_ui_lock();

    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x0e1116), LV_PART_MAIN);
    lv_obj_set_style_pad_all(scr, 0, LV_PART_MAIN);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);

    /* Top bar: back button + centered title. */
    lv_obj_t *bar = lv_obj_create(scr);
    lv_obj_set_size(bar, LV_PCT(100), 56);
    lv_obj_set_style_radius(bar, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(bar, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_pad_left(bar, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_right(bar, 12, LV_PART_MAIN);
    lv_obj_remove_flag(bar, LV_OBJ_FLAG_SCROLLABLE);

    s_back = lv_button_create(bar);
    lv_obj_align(s_back, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_add_event_cb(s_back, back_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *back_lbl = lv_label_create(s_back);
    lv_label_set_text(back_lbl, LV_SYMBOL_LEFT);

    s_title = lv_label_create(bar);
    lv_obj_set_style_text_color(s_title, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_center(s_title);

    /* Notification bell (right) + the shared on-screen keyboard. */
    os_notify_init(bar);
    os_input_init();

    /* Content area fills the rest. */
    s_content = lv_obj_create(scr);
    lv_obj_set_width(s_content, LV_PCT(100));
    lv_obj_set_flex_grow(s_content, 1);
    lv_obj_set_style_radius(s_content, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_content, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_content, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_content, 0, LV_PART_MAIN);
    lv_obj_remove_flag(s_content, LV_OBJ_FLAG_SCROLLABLE);

    os_app_open("launcher");

    os_ui_unlock();
}
