#include "os_notify.h"

#include <stdio.h>
#include <string.h>

#include "os_ui.h"

#define OS_NOTE_MAX      16
#define OS_NOTE_TITLE_LEN 48
#define OS_NOTE_BODY_LEN  96

typedef struct {
    char            title[OS_NOTE_TITLE_LEN];
    char            body[OS_NOTE_BODY_LEN];
    os_note_level_t level;
} note_t;

static note_t   s_notes[OS_NOTE_MAX];
static int      s_count;   /* total stored (capped at OS_NOTE_MAX) */
static int      s_head;    /* next write slot */
static int      s_unread;

static lv_obj_t *s_bell;
static lv_obj_t *s_badge;
static lv_obj_t *s_center;  /* notification-center overlay, or NULL */

static uint32_t level_color(os_note_level_t l)
{
    switch (l) {
        case OS_NOTE_ALERT: return 0xe5484d;
        case OS_NOTE_WARN:  return 0xe3b341;
        default:            return 0x3fb950;
    }
}

static void refresh_badge(void)
{
    if (s_badge == NULL) return;
    if (s_unread > 0) {
        char b[8];
        snprintf(b, sizeof(b), "%d", s_unread > 99 ? 99 : s_unread);
        lv_label_set_text(s_badge, b);
        lv_obj_remove_flag(s_badge, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_badge, LV_OBJ_FLAG_HIDDEN);
    }
}

static void close_center(lv_event_t *e)
{
    (void)e;
    if (s_center != NULL) {
        lv_obj_delete(s_center);
        s_center = NULL;
    }
}

static void open_center(lv_event_t *e)
{
    (void)e;
    if (s_center != NULL) return;

    s_unread = 0;
    refresh_badge();

    s_center = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_center, LV_PCT(92), LV_PCT(80));
    lv_obj_align(s_center, LV_ALIGN_TOP_MID, 0, 60);
    lv_obj_set_style_bg_color(s_center, lv_color_hex(0x0d1117), LV_PART_MAIN);
    lv_obj_set_style_border_color(s_center, lv_color_hex(0x30363d), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_center, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(s_center, 14, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_center, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(s_center, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_center, 8, LV_PART_MAIN);

    lv_obj_t *close = lv_button_create(s_center);
    lv_obj_set_width(close, LV_PCT(100));
    lv_obj_add_event_cb(close, close_center, LV_EVENT_CLICKED, NULL);
    lv_obj_t *cl = lv_label_create(close);
    lv_label_set_text(cl, "Close");
    lv_obj_center(cl);

    if (s_count == 0) {
        lv_obj_t *empty = lv_label_create(s_center);
        lv_label_set_text(empty, "No notifications");
        lv_obj_set_style_text_color(empty, lv_color_hex(0x7d8590), LV_PART_MAIN);
        return;
    }

    /* Newest first. */
    for (int n = 0; n < s_count; n++) {
        int idx = (s_head - 1 - n + OS_NOTE_MAX) % OS_NOTE_MAX;
        note_t *note = &s_notes[idx];

        lv_obj_t *card = lv_obj_create(s_center);
        lv_obj_set_width(card, LV_PCT(100));
        lv_obj_set_height(card, LV_SIZE_CONTENT);
        lv_obj_set_style_bg_color(card, lv_color_hex(0x161b22), LV_PART_MAIN);
        lv_obj_set_style_border_width(card, 0, LV_PART_MAIN);
        lv_obj_set_style_radius(card, 10, LV_PART_MAIN);
        lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_all(card, 10, LV_PART_MAIN);
        lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *title = lv_label_create(card);
        lv_label_set_text(title, note->title);
        lv_obj_set_style_text_color(title, lv_color_hex(level_color(note->level)),
                                    LV_PART_MAIN);
        if (note->body[0] != '\0') {
            lv_obj_t *body = lv_label_create(card);
            lv_label_set_text(body, note->body);
            lv_obj_set_style_text_color(body, lv_color_hex(0xc9d1d9), LV_PART_MAIN);
            lv_label_set_long_mode(body, LV_LABEL_LONG_WRAP);
            lv_obj_set_width(body, LV_PCT(100));
        }
    }
}

void os_notify_init(lv_obj_t *statusbar)
{
    s_bell = lv_button_create(statusbar);
    lv_obj_align(s_bell, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_set_style_bg_opa(s_bell, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(s_bell, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(s_bell, open_center, LV_EVENT_CLICKED, NULL);

    lv_obj_t *icon = lv_label_create(s_bell);
    lv_label_set_text(icon, LV_SYMBOL_BELL);
    lv_obj_center(icon);

    s_badge = lv_label_create(statusbar);
    lv_obj_align_to(s_badge, s_bell, LV_ALIGN_TOP_RIGHT, 4, -2);
    lv_obj_set_style_bg_color(s_badge, lv_color_hex(0xe5484d), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_badge, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_badge, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_set_style_radius(s_badge, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(s_badge, 5, LV_PART_MAIN);
    lv_obj_add_flag(s_badge, LV_OBJ_FLAG_HIDDEN);
}

void os_notify_post(const char *app_id, os_note_level_t level,
                    const char *title, const char *body)
{
    (void)app_id;
    os_ui_lock();

    note_t *slot = &s_notes[s_head];
    slot->level = level;
    strlcpy(slot->title, title ? title : "", sizeof(slot->title));
    strlcpy(slot->body, body ? body : "", sizeof(slot->body));
    s_head = (s_head + 1) % OS_NOTE_MAX;
    if (s_count < OS_NOTE_MAX) s_count++;
    s_unread++;
    refresh_badge();

    os_ui_unlock();
}
