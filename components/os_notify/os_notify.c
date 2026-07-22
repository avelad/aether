#include "os_notify.h"

#include "aether_icons.h"
#include "os_haptic.h"

#include <string.h>

#include "os_ui.h"

#define OS_NOTE_MAX       16
#define OS_NOTE_ID_LEN    20
#define OS_NOTE_TITLE_LEN 48
#define OS_NOTE_BODY_LEN  96

typedef struct {
    char            app_id[OS_NOTE_ID_LEN];
    char            title[OS_NOTE_TITLE_LEN];
    char            body[OS_NOTE_BODY_LEN];
    os_note_level_t level;
} note_t;

/* Remove one stored notification, keeping the ring compact. */
static void drop_note(const char *app_id, const char *title);

static note_t s_notes[OS_NOTE_MAX];
static int    s_count;   /* stored, capped at OS_NOTE_MAX */
static int    s_head;    /* next write slot */
static int    s_unread;

static const os_notify_provider_t *s_provider;
static void (*s_header_builder)(lv_obj_t *parent);
static lv_obj_t *s_shade;
static char      s_pending[OS_NOTE_ID_LEN];

void os_notify_set_provider(const os_notify_provider_t *provider)
{
    s_provider = provider;
}

void os_notify_set_header_builder(void (*builder)(lv_obj_t *parent))
{
    s_header_builder = builder;
}

int os_notify_unread(void) { return s_unread; }

static void close_shade(void)
{
    if (s_shade != NULL) {
        lv_obj_delete(s_shade);
        s_shade = NULL;
    }
}

static void close_async(void *p) { (void)p; close_shade(); }

static void shade_gesture_cb(lv_event_t *e)
{
    (void)e;
    if (lv_indev_get_gesture_dir(lv_indev_active()) == LV_DIR_TOP)
        lv_async_call(close_async, NULL);
}

static void open_close_async(void *p)
{
    (void)p;
    if (s_provider != NULL && s_provider->open != NULL && s_pending[0] != '\0') {
        s_provider->open(s_pending);
    }
    close_shade();
}

static void backdrop_cb(lv_event_t *e)
{
    if (lv_event_get_target(e) == s_shade) lv_async_call(close_async, NULL);
}

/* The ring is oldest-to-newest around s_head; removing means shifting the
 * survivors down so the order the shade renders stays right. */
static void drop_note(const char *app_id, const char *title)
{
    for (int i = 0; i < s_count; i++) {
        int idx = (s_head - 1 - i + OS_NOTE_MAX) % OS_NOTE_MAX;
        if (strcmp(s_notes[idx].app_id, app_id) != 0) continue;
        if (title && strcmp(s_notes[idx].title, title) != 0) continue;

        /* Close the gap by pulling every older entry one slot forward. */
        for (int k = i; k < s_count - 1; k++) {
            int dst = (s_head - 1 - k + OS_NOTE_MAX) % OS_NOTE_MAX;
            int src = (s_head - 2 - k + OS_NOTE_MAX) % OS_NOTE_MAX;
            s_notes[dst] = s_notes[src];
        }
        s_head = (s_head - 1 + OS_NOTE_MAX) % OS_NOTE_MAX;
        s_count--;
        return;
    }
}

/* Tapping opens the app -- and the notification has served its purpose, so it
 * goes. Leaving read notifications piled up is how a shade becomes noise. */
static void row_cb(lv_event_t *e)
{
    /* Copy the id BEFORE dropping: drop_note() compacts the ring, so the
     * pointer handed to this callback would then be looking at a different
     * notification -- which is how tapping any of them opened Settings. */
    strlcpy(s_pending, (const char *)lv_event_get_user_data(e), sizeof(s_pending));

    lv_obj_t *card = lv_event_get_target(e);
    note_t *n = (note_t *)lv_obj_get_user_data(card);
    if (n) drop_note(n->app_id, n->title);

    lv_async_call(open_close_async, NULL);
}

/* Swipe a card left to dismiss it without opening anything. */
static void card_gesture_cb(lv_event_t *e)
{
    if (lv_indev_get_gesture_dir(lv_indev_active()) != LV_DIR_LEFT) return;
    lv_obj_t *card = lv_event_get_target(e);
    note_t *n = (note_t *)lv_obj_get_user_data(card);
    if (n) {
        char id[OS_NOTE_ID_LEN], title[OS_NOTE_TITLE_LEN];
        strlcpy(id, n->app_id, sizeof id);
        strlcpy(title, n->title, sizeof title);
        drop_note(id, title);
    }
    lv_obj_delete(card);
}

static void add_row(lv_obj_t *panel, note_t *n)
{
    const char *icon = (s_provider && s_provider->icon) ? s_provider->icon(n->app_id) : NULL;
    uint32_t    color = (s_provider && s_provider->color) ? s_provider->color(n->app_id) : 0x30363d;
    const char *appnm = (s_provider && s_provider->name) ? s_provider->name(n->app_id) : n->app_id;

    lv_obj_t *card = lv_obj_create(panel);
    lv_obj_set_width(card, LV_PCT(100));
    lv_obj_set_height(card, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_border_width(card, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(card, 12, LV_PART_MAIN);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_all(card, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_column(card, 10, LV_PART_MAIN);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_user_data(card, n);
    lv_obj_add_event_cb(card, row_cb, LV_EVENT_CLICKED, n->app_id);
    /* Without clearing the flag the swipe would be delivered to the layer, not
     * to this card -- see the note where the shade is built. */
    lv_obj_remove_flag(card, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(card, card_gesture_cb, LV_EVENT_GESTURE, NULL);

    lv_obj_t *badge = lv_obj_create(card);
    lv_obj_set_size(badge, 38, 38);
    lv_obj_set_style_radius(badge, 10, LV_PART_MAIN);
    lv_obj_set_style_bg_color(badge, lv_color_hex(color), LV_PART_MAIN);
    lv_obj_set_style_border_width(badge, 0, LV_PART_MAIN);
    lv_obj_remove_flag(badge, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(badge, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *sym = lv_label_create(badge);
    lv_label_set_text(sym, icon ? icon : AETHER_SYM_BELL);
    /* 20 px, not the launcher's 28: the badge is 38 px and LVGL fonts are
     * fixed-size bitmaps, so the larger face would overflow it. */
    lv_obj_set_style_text_font(sym, &aether_icons_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(sym, lv_color_hex(0xffffff), LV_PART_MAIN);
    lv_obj_center(sym);

    lv_obj_t *col = lv_obj_create(card);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(col, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(col, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(col, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, 2, LV_PART_MAIN);
    lv_obj_remove_flag(col, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(col, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *app = lv_label_create(col);
    lv_label_set_text(app, appnm);
    lv_obj_set_style_text_color(app, lv_color_hex(0x7d8590), LV_PART_MAIN);

    lv_obj_t *title = lv_label_create(col);
    lv_label_set_text(title, n->title);
    lv_obj_set_style_text_color(title, lv_color_hex(0xffffff), LV_PART_MAIN);

    if (n->body[0] != '\0') {
        lv_obj_t *body = lv_label_create(col);
        lv_label_set_text(body, n->body);
        lv_obj_set_style_text_color(body, lv_color_hex(0xc9d1d9), LV_PART_MAIN);
        lv_label_set_long_mode(body, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(body, LV_PCT(100));
    }
}

void os_notify_toggle_shade(void)
{
    /* The status bar opens it, so the status bar should close it -- having to
     * find a bare patch of backdrop was the only way out before. */
    if (s_shade != NULL) { lv_async_call(close_async, NULL); return; }
    os_notify_open_shade();
}

void os_notify_open_shade(void)
{
    if (s_shade != NULL) return;
    s_unread = 0;

    s_shade = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_shade, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_shade, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_shade, LV_OPA_40, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_shade, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_shade, 0, LV_PART_MAIN);
    /* Closing it was a click on whatever sliver of backdrop the panel left
     * over -- and over a full-screen app there is barely any. Swipe up now
     * closes it, which is how it was opened. */
    /* LVGL walks UP from the pressed object while LV_OBJ_FLAG_GESTURE_BUBBLE is
     * set, and that flag is on by default for everything with a parent -- so a
     * gesture is delivered to the top-most ancestor, i.e. the layer, and never
     * to a handler sitting on a child. Clearing the flag here makes the walk
     * stop on this object, which is the only way it hears the swipe. */
    lv_obj_remove_flag(s_shade, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(s_shade, shade_gesture_cb, LV_EVENT_GESTURE, NULL);
    lv_obj_add_event_cb(s_shade, backdrop_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *panel = lv_obj_create(s_shade);
    lv_obj_set_size(panel, LV_PCT(100), LV_PCT(74));
    lv_obj_align(panel, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_color(panel, lv_color_hex(0x0d1117), LV_PART_MAIN);
    lv_obj_set_style_border_width(panel, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(panel, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(panel, 12, LV_PART_MAIN);
    lv_obj_set_flex_flow(panel, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(panel, 8, LV_PART_MAIN);

    lv_obj_t *hint = lv_label_create(panel);
    lv_label_set_text(hint, LV_SYMBOL_UP);   /* swipe up closes it */
    lv_obj_set_style_text_color(hint, lv_color_hex(0x484f58), LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(hint, 4, LV_PART_MAIN);

    /* Quick controls (control center) at the top of the shade. */
    if (s_header_builder != NULL) s_header_builder(panel);

    if (s_count == 0) {
        lv_obj_t *empty = lv_label_create(panel);
        lv_label_set_text(empty, "No notifications");
        lv_obj_set_style_text_color(empty, lv_color_hex(0x7d8590), LV_PART_MAIN);
        return;
    }
    for (int i = 0; i < s_count; i++) {
        int idx = (s_head - 1 - i + OS_NOTE_MAX) % OS_NOTE_MAX;
        add_row(panel, &s_notes[idx]);
    }
}

void os_notify_post(const char *app_id, os_note_level_t level,
                    const char *title, const char *body)
{
    os_ui_lock();
    note_t *slot = &s_notes[s_head];
    slot->level = level;
    strlcpy(slot->app_id, app_id ? app_id : "", sizeof(slot->app_id));
    strlcpy(slot->title, title ? title : "", sizeof(slot->title));
    strlcpy(slot->body, body ? body : "", sizeof(slot->body));
    s_head = (s_head + 1) % OS_NOTE_MAX;
    if (s_count < OS_NOTE_MAX) s_count++;
    s_unread++;
    os_ui_unlock();

    /* Buzz outside the UI lock — os_haptic talks I2C and shouldn't hold it. */
    os_haptic_alert();
}
