#include "os_notify.h"
#include "os_front_led.h"

#include "aether_font.h"

#include "aether_icons.h"
#include "os_audio.h"
#include "os_haptic.h"

#include <string.h>

#include "nvs.h"
#include "os_glyph.h"
#include "os_label.h"
#include "os_metrics.h"
#include "os_palette.h"
#include "os_ui.h"
#include "esp_attr.h"

#define OS_NOTE_MAX 16

typedef struct {
    uint32_t id;
    char app_id[OS_NOTE_ID_LEN];
    char title[OS_NOTE_TITLE_LEN];
    char body[OS_NOTE_BODY_LEN];
    char ref[OS_NOTE_REF_LEN];   /* opaque to us; see the header */
    os_note_level_t level;
    bool unread;
    char action[32];     /* the button's caption; "": no button */
    void (*on_action)(void);
#if OS_FRONT_LED_SUPPORTED
    bool front_led_pending;  /* acknowledged by a real unlock */
#endif
} note_t;

/* The reference of the notification whose app is being opened right now.
 *
 * One slot, not a queue: only one notification can be acted on at a time, and
 * the app reads it as it comes forward. Cleared on read so that opening the
 * same app by hand afterwards does not land back on the same conversation. */
static char s_open_ref[OS_NOTE_REF_LEN];
static char s_open_app[OS_NOTE_ID_LEN];

/* Remove one stored notification, keeping the ring compact. */
static void drop_note(const char *app_id, const char *title);
static void banner_close(void);

EXT_RAM_BSS_ATTR static note_t s_notes[OS_NOTE_MAX];
static int s_count;   /* stored, capped at OS_NOTE_MAX */
static int s_head;    /* next write slot */
static uint32_t s_next_id, s_revision;
static bool s_locked;

#if OS_FRONT_LED_SUPPORTED
static void front_led_refresh(void)
{
    bool pending = false;
    for (int i = 0; i < s_count; i++) {
        const int idx = (s_head - 1 - i + OS_NOTE_MAX) % OS_NOTE_MAX;
        pending |= s_notes[idx].front_led_pending;
    }
    os_front_led_pending(pending);
}

static bool front_led_should_arm(const char *app_id, bool interrupt)
{
    return interrupt && (s_locked || !os_front_led_screen_is_on()) && !os_notify_app_muted(app_id);
}
#endif

/* The stored notification matching an app id and (optionally) a title, or NULL.
 * Used to recover a reference just before the notification is dropped. */
static const note_t *find_note(const char *app_id, const char *title)
{
    if (app_id == NULL || app_id[0] == '\0') {
        return NULL;
    }
    for (int i = 0; i < s_count; i++) {
        const note_t *n = &s_notes[i];
        if (strcmp(n->app_id, app_id) != 0) {
            continue;
        }
        if (title != NULL && strcmp(n->title, title) != 0) {
            continue;
        }
        return n;
    }
    return NULL;
}
static int s_unread;

static const os_notify_provider_t *s_provider;
static void (*s_header_builder)(lv_obj_t *parent);
static lv_obj_t *s_shade;
static lv_obj_t *s_banner;
static lv_timer_t *s_banner_timer;
static uint32_t s_banner_id; /* the stored entry it announces; 0 = none */
static char s_banner_app[OS_NOTE_ID_LEN];
static char s_banner_title[OS_NOTE_TITLE_LEN];
static int s_banner_secs = -1;      /* -1 = not loaded yet */
static char s_pending[OS_NOTE_ID_LEN];

void os_notify_set_provider(const os_notify_provider_t *provider)
{
    s_provider = provider;
}

void os_notify_set_header_builder(void (*builder)(lv_obj_t *parent))
{
    s_header_builder = builder;
}

int os_notify_unread(void)
{
    return s_unread;
}

int os_notify_count(void)
{
    return s_count;
}
uint32_t os_notify_revision(void)
{
    return s_revision;
}

static void remove_index(int index)
{
    const int removed = (s_head - 1 - index + OS_NOTE_MAX) % OS_NOTE_MAX;
    /* The banner goes with its entry: left up, it covers the app and offers a
     * tap that has nothing to open. */
    if (s_banner_id && s_notes[removed].id == s_banner_id) {
        banner_close();
    }
    if (s_notes[removed].unread) {
        s_unread--;
    }
    /* Fill the deleted slot with NEWER entries, then move the write cursor
     * back. Moving older entries forward and also decrementing s_head loses
     * the newest survivor and keeps the deleted oldest entry inside the ring. */
    for (int k = index; k > 0; k--) {
        int dst = (s_head - 1 - k + OS_NOTE_MAX) % OS_NOTE_MAX;
        int src = (s_head - k + OS_NOTE_MAX) % OS_NOTE_MAX;
        s_notes[dst] = s_notes[src];
    }
    s_head = (s_head - 1 + OS_NOTE_MAX) % OS_NOTE_MAX;
    s_count--;
    s_revision++;
#if OS_FRONT_LED_SUPPORTED
    front_led_refresh();
#endif
}

const char *os_notify_app_name(const char *app_id)
{
    const char *n = (s_provider && s_provider->name) ? s_provider->name(app_id) : NULL;
    if (n) {
        return n;
    }
    if (app_id) {
        return app_id;
    }
    return "";
}

uint32_t os_notify_app_color(const char *app_id)
{
    return (s_provider && s_provider->color) ? s_provider->color(app_id) : OS_C_LINE;
}

void os_notify_activate(int index)
{
    os_ui_lock();
    os_note_view_t v;
    if (s_locked || !os_notify_at(index, &v)) {
        os_ui_unlock();
        return;
    }

    /* Copied before anything is dropped: drop_note() compacts the ring, so the
     * pointers in `v` would then describe a different notification. The same
     * trap row_cb() documents, and the reason this is one function. */
    char id[OS_NOTE_ID_LEN];
    strlcpy(id, v.app_id, sizeof id);
    strlcpy(s_open_ref, v.ref, sizeof s_open_ref);
    strlcpy(s_open_app, v.ref[0] ? id : "", sizeof s_open_app);

    remove_index(index);
    if (s_provider && s_provider->open && id[0]) {
        s_provider->open(id);
    }
    os_ui_unlock();
}

bool os_notify_activate_id(uint32_t id)
{
    bool found = false;
    os_ui_lock();
    if (!s_locked && id) {
        for (int i = 0; i < s_count; i++) {
            os_note_view_t v;
            if (os_notify_at(i, &v) && v.id == id) {
                os_notify_activate(i);
                found = true;
                break;
            }
        }
    }
    os_ui_unlock();
    return found;
}

bool os_notify_at(int index, os_note_view_t *out)
{
    if (out == NULL || index < 0 || index >= s_count) {
        return false;
    }
    /* The store is a ring written forward from s_head, so the newest entry is
     * the one behind the write cursor. Same walk drop_note() uses. */
    const int idx = (s_head - 1 - index + OS_NOTE_MAX) % OS_NOTE_MAX;
    const note_t *n = &s_notes[idx];
    out->id = n->id;
    out->app_id = n->app_id;
    out->title = n->title;
    out->body = n->body;
    out->ref = n->ref;
    out->level = n->level;
    return true;
}

/* --- banner ----------------------------------------------------------- */

#define BANNER_DEFAULT_S 5

int os_notify_banner_seconds(void)
{
    if (s_banner_secs < 0) {
        s_banner_secs = BANNER_DEFAULT_S;
        nvs_handle_t h;
        if (nvs_open("notify", NVS_READONLY, &h) == ESP_OK) {
            int32_t v;
            if (nvs_get_i32(h, "bansec", &v) == ESP_OK && v >= 0 && v <= 30) {
                s_banner_secs = (int)v;
            }
            nvs_close(h);
        }
    }
    return s_banner_secs;
}

void os_notify_set_banner_seconds(int secs)
{
    if (secs < 0) {
        secs = 0;
    }
    if (secs > 30) {
        secs = 30;
    }
    s_banner_secs = secs;
    nvs_handle_t h;
    if (nvs_open("notify", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "bansec", (int32_t)secs);
        nvs_commit(h);
        nvs_close(h);
    }
}

/* --- per-app mute ------------------------------------------------------- */

/* MUTE MEANS QUIET, NOT GONE. A muted app still reaches the shade; what it
 * loses is the banner over whatever you were doing and the buzz.
 *
 * The alternative — dropping the notification — is tempting and wrong here.
 * The things that notify on this device include a new aircraft overhead and an
 * unwanted tracker following you, and "I turned off the interruptions" is not
 * the same sentence as "I chose not to be told". Silencing is reversible by
 * opening the shade; discarding is not reversible at all.
 *
 * One NVS key per app rather than a bitmask over the app list: the list is not
 * stable — apps come and go between firmware versions — and a bitmask would
 * silently re-point at whatever moved into that slot. */
static void mute_key(char *out, size_t cap, const char *app_id)
{
    /* NVS keys are 15 characters. "m_" plus the slug fits every app id we have
     * and is truncated rather than rejected if one ever gets long — two apps
     * would then share a key, so the prefix is deliberately short. */
    snprintf(out, cap, "m_%s", app_id ? app_id : "");
}

bool os_notify_app_muted(const char *app_id)
{
    if (app_id == NULL || app_id[0] == '\0') {
        return false;
    }
    char key[16];
    mute_key(key, sizeof key, app_id);

    bool muted = false;
    nvs_handle_t h;
    if (nvs_open("notify", NVS_READONLY, &h) == ESP_OK) {
        /* i32 like the banner setting above, not u8: one integer type in this
         * namespace, and the simulator's NVS shim implements exactly that one.
         * A second type here would compile on the board and silently do
         * nothing on the host, where every test runs. */
        int32_t v = 0;
        if (nvs_get_i32(h, key, &v) == ESP_OK) {
            muted = (v != 0);
        }
        nvs_close(h);
    }
    return muted;
}

void os_notify_set_app_muted(const char *app_id, bool muted)
{
    if (app_id == NULL || app_id[0] == '\0') {
        return;
    }
    char key[16];
    mute_key(key, sizeof key, app_id);

    nvs_handle_t h;
    if (nvs_open("notify", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, key, muted ? 1 : 0);
        nvs_commit(h);
        nvs_close(h);
    }
#if OS_FRONT_LED_SUPPORTED
    if (muted) {
        os_ui_lock();
        for (int i = 0; i < s_count; i++) {
            const int idx = (s_head - 1 - i + OS_NOTE_MAX) % OS_NOTE_MAX;
            if (!strcmp(s_notes[idx].app_id, app_id)) {
                s_notes[idx].front_led_pending = false;
            }
        }
        front_led_refresh();
        os_ui_unlock();
    }
#endif
}

static void banner_close(void)
{
    if (s_banner_timer) {
        lv_timer_delete(s_banner_timer);
        s_banner_timer = NULL;
    }
    if (s_banner) {
        lv_obj_delete(s_banner);
        s_banner = NULL;
    }
    s_banner_id = 0;
    s_banner_app[0] = '\0';
    s_banner_title[0] = '\0';
}

static void banner_close_async(void *p)
{
    (void)p;
    banner_close();
}

static void banner_timeout(lv_timer_t *t)
{
    (void)t;
    /* Drop the handle HERE. The timer is created with repeat_count 1, so LVGL
     * deletes and frees it the moment this returns — after which s_banner_timer
     * is a dangling pointer that banner_close() would hand to lv_timer_delete()
     * a second time.
     *
     * That was a use-after-free on every banner that timed out rather than
     * being dismissed, which is to say on most of them. It only became easy to
     * see once alarms started posting a notification on a schedule; before that
     * it corrupted the heap quietly. Found by AddressSanitizer, not by reading. */
    s_banner_timer = NULL;
    lv_async_call(banner_close_async, NULL);
}

static void banner_open_async(void *p)
{
    (void)p;
    if (s_locked) {
        return;
    }
    char id[OS_NOTE_ID_LEN];
    char title[OS_NOTE_TITLE_LEN];
    strlcpy(id, s_banner_app, sizeof id);
    strlcpy(title, s_banner_title, sizeof title);
    banner_close();
    /* Acting on a notification consumes it. Leaving it in the shade after the
     * user has already tapped it and been taken to the app is how the shade
     * fills with things everyone has dealt with. */
    /* Published BEFORE the app is opened, because the app reads it in its
     * create path — which runs inside that open() call. */
    const note_t *n = find_note(id, title[0] ? title : NULL);
    strlcpy(s_open_ref, n ? n->ref : "", sizeof s_open_ref);
    strlcpy(s_open_app, n && n->ref[0] ? id : "", sizeof s_open_app);

    if (id[0]) {
        drop_note(id, title[0] ? title : NULL);
    }
    if (s_provider && s_provider->open && id[0]) {
        s_provider->open(id);
    }
}

static void banner_click_cb(lv_event_t *e)
{
    (void)e;
    lv_async_call(banner_open_async, NULL);
}

static void banner_gesture_cb(lv_event_t *e)
{
    (void)e;
    if (lv_indev_get_gesture_dir(lv_indev_active()) == LV_DIR_LEFT) {
        lv_async_call(banner_close_async, NULL);
    }
}

static void banner_show(const note_t *n)
{
    if (s_locked) {
        return;
    }
    int secs = os_notify_banner_seconds();
    if (secs <= 0) {
        return;
    }

    banner_close();          /* one at a time: the new one replaces the last */

    const char *icon = (s_provider && s_provider->icon) ? s_provider->icon(n->app_id) : NULL;
    const void *icon_img = (s_provider && s_provider->icon_img) ? s_provider->icon_img(n->app_id) : NULL;
    uint32_t color = (s_provider && s_provider->color) ? s_provider->color(n->app_id) : OS_C_LINE;
    const char *appnm = (s_provider && s_provider->name) ? s_provider->name(n->app_id) : n->app_id;
    s_banner_id = n->id;
    strlcpy(s_banner_app, n->app_id, sizeof s_banner_app);
    strlcpy(s_banner_title, n->title, sizeof s_banner_title);

    s_banner = lv_obj_create(lv_layer_top());
    /* Same layer, same missing font inheritance — and a banner
     * carries whatever title and body an app handed it. */
    lv_obj_set_style_text_font(s_banner, &aether_font_16, LV_PART_MAIN);
    lv_obj_set_width(s_banner, LV_PCT(94));
    lv_obj_set_height(s_banner, LV_SIZE_CONTENT);
    /* Below the V1 TFT's camera hole in portrait, not across it. */
    lv_obj_align(s_banner, LV_ALIGN_TOP_MID, 0, os_ui_cutout_top() > 0 ? os_ui_cutout_top() : 34);
    lv_obj_set_style_bg_color(s_banner, lv_color_hex(OS_C_SHEET), LV_PART_MAIN);
    lv_obj_set_style_border_color(s_banner, lv_color_hex(OS_C_LINE), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_banner, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(s_banner, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_banner, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_column(s_banner, 10, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(s_banner, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_banner, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_banner, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START);
    lv_obj_set_scrollable(s_banner, false);
    lv_obj_set_gesture_bubble(s_banner, false);
    lv_obj_add_event_cb(s_banner, banner_click_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_banner, banner_gesture_cb, LV_EVENT_GESTURE, NULL);

    lv_obj_t *badge = lv_obj_create(s_banner);
    lv_obj_set_size(badge, 34, 34);
    lv_obj_set_style_radius(badge, 9, LV_PART_MAIN);
    lv_obj_set_style_bg_color(badge, lv_color_hex(color), LV_PART_MAIN);
    lv_obj_set_style_border_width(badge, 0, LV_PART_MAIN);
    lv_obj_set_clickable(badge, false);
    lv_obj_set_scrollable(badge, false);
    lv_obj_t *sym = os_glyph_create(badge, icon ? icon : AETHER_SYM_BELL, icon_img, &aether_icons_20, OS_C_WHITE);
    lv_obj_center(sym);

    lv_obj_t *col = lv_obj_create(s_banner);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(col, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(col, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(col, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, 2, LV_PART_MAIN);
    lv_obj_set_clickable(col, false);
    lv_obj_set_scrollable(col, false);

    lv_obj_t *a = lv_label_create(col);
    lv_label_set_text(a, appnm);
    lv_obj_set_style_text_color(a, lv_color_hex(OS_C_DIM), LV_PART_MAIN);

    lv_obj_t *t = lv_label_create(col);
    lv_label_set_text(t, n->title);
    os_label_scroll(t);
    lv_obj_set_width(t, LV_PCT(100));
    lv_obj_set_style_text_color(t, lv_color_hex(OS_C_WHITE), LV_PART_MAIN);

    if (n->body[0] != '\0') {
        lv_obj_t *body = lv_label_create(col);
        lv_label_set_text(body, n->body);
        lv_label_set_long_mode(body, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(body, LV_PCT(100));
        lv_obj_set_style_text_color(body, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
    }

    s_banner_timer = lv_timer_create(banner_timeout, (uint32_t)secs * 1000, NULL);
    lv_timer_set_repeat_count(s_banner_timer, 1);
}

static void close_shade(void)
{
    if (s_shade != NULL) {
        lv_obj_delete(s_shade);
        s_shade = NULL;
    }
}

void os_notify_set_locked(bool locked)
{
    os_ui_lock();
#if OS_FRONT_LED_SUPPORTED
    /* Runs under the same lock as posting, before the calendar's unlock
     * listener. A notification arriving afterwards belongs to the new state.
     * Acknowledging an indicator never changes app/message unread state. */
    if (s_locked && !locked) {
        for (int i = 0; i < s_count; i++) {
            const int idx = (s_head - 1 - i + OS_NOTE_MAX) % OS_NOTE_MAX;
            s_notes[idx].front_led_pending = false;
        }
        front_led_refresh();
    }
#endif
    s_locked = locked;
    if (locked) {
        banner_close();
        close_shade();
        s_pending[0] = s_open_ref[0] = s_open_app[0] = '\0';
    }
    os_ui_unlock();
}

static void close_async(void *p)
{
    (void)p;
    close_shade();
}

static void shade_gesture_cb(lv_event_t *e)
{
    (void)e;
    if (lv_indev_get_gesture_dir(lv_indev_active()) == LV_DIR_TOP) {
        lv_async_call(close_async, NULL);
    }
}

static void open_close_async(void *p)
{
    (void)p;
    if (!s_locked && s_provider != NULL && s_provider->open != NULL && s_pending[0] != '\0') {
        s_provider->open(s_pending);
    }
    close_shade();
}

static void backdrop_cb(lv_event_t *e)
{
    (void)e;   /* the backdrop and the top grip both mean "close" */
    lv_async_call(close_async, NULL);
}

/* The ring is oldest-to-newest around s_head; removing means shifting the
 * survivors down so the order the shade renders stays right. */
/* Drop every notification from an app carrying this reference.
 *
 * BY REFERENCE AND NOT BY TITLE, because for a message the title is whoever
 * sent it and the reference is which conversation it belongs to. Those are the
 * same thing in a direct message and completely different on a channel, where
 * five people talking produced five notifications no single title could clear.
 *
 * Returns how many went, so the unread count can be corrected by the caller. */
static int drop_note_ref(const char *app_id, const char *ref)
{
    if (app_id == NULL || ref == NULL || ref[0] == '\0') {
        return 0;
    }
    int gone = 0;
    /* Restart the walk after each removal: the compaction below moves entries,
     * so an index kept across one is not the entry it was. */
    for (;;) {
        int found = -1;
        for (int i = 0; i < s_count; i++) {
            int idx = (s_head - 1 - i + OS_NOTE_MAX) % OS_NOTE_MAX;
            if (strcmp(s_notes[idx].app_id, app_id) != 0) {
                continue;
            }
            if (strcmp(s_notes[idx].ref, ref) != 0) {
                continue;
            }
            found = i;
            break;
        }
        if (found < 0) {
            break;
        }
        remove_index(found);
        gone++;
    }
    return gone;
}

static void drop_note(const char *app_id, const char *title)
{
    for (int i = 0; i < s_count; i++) {
        int idx = (s_head - 1 - i + OS_NOTE_MAX) % OS_NOTE_MAX;
        if (strcmp(s_notes[idx].app_id, app_id) != 0) {
            continue;
        }
        if (title && strcmp(s_notes[idx].title, title) != 0) {
            continue;
        }

        /* Compact without changing survivor identity or newest-first order. */
        remove_index(i);
        return;
    }
}

/* Tapping opens the app -- and the notification has served its purpose, so it
 * goes. Leaving read notifications piled up is how a shade becomes noise. */
static void row_cb(lv_event_t *e)
{
    if (s_locked) {
        return;
    }
    /* Copy the id BEFORE dropping: drop_note() compacts the ring, so the
     * pointer handed to this callback would then be looking at a different
     * notification -- which is how tapping any of them opened Settings. */
    strlcpy(s_pending, (const char *)lv_event_get_user_data(e), sizeof(s_pending));

    lv_obj_t *card = lv_event_get_target(e);
    note_t *n = (note_t *)lv_obj_get_user_data(card);
    /* Captured from the tapped card, not looked up by app id: the shade can
     * hold several notifications from one app, and opening the newest when the
     * oldest was tapped would take somebody to the wrong conversation. */
    strlcpy(s_open_ref, n ? n->ref : "", sizeof s_open_ref);
    strlcpy(s_open_app, (n && n->ref[0]) ? n->app_id : "", sizeof s_open_app);
    if (n) {
        drop_note(n->app_id, n->title);
    }

    lv_async_call(open_close_async, NULL);
}

/* Swipe a card left to dismiss it without opening anything. */
static void card_gesture_cb(lv_event_t *e)
{
    if (lv_indev_get_gesture_dir(lv_indev_active()) != LV_DIR_LEFT) {
        return;
    }
    lv_obj_t *card = lv_event_get_target(e);
    note_t *n = (note_t *)lv_obj_get_user_data(card);
    if (n) {
        char id[OS_NOTE_ID_LEN];
        char title[OS_NOTE_TITLE_LEN];
        strlcpy(id, n->app_id, sizeof id);
        strlcpy(title, n->title, sizeof title);
        drop_note(id, title);
    }
    lv_obj_delete(card);
}

static void action_cb(lv_event_t *e)
{
    const note_t *n = lv_event_get_user_data(e);
    void (*fn)(void) = n->on_action;
    /* Its card goes with the shade; what it did is the poster's to tell. */
    lv_async_call(close_async, NULL);
    if (!s_locked && fn) {
        fn();
    }
}

static void add_row(lv_obj_t *panel, note_t *n)
{
    const char *icon = (s_provider && s_provider->icon) ? s_provider->icon(n->app_id) : NULL;
    const void *icon_img = (s_provider && s_provider->icon_img) ? s_provider->icon_img(n->app_id) : NULL;
    uint32_t color = (s_provider && s_provider->color) ? s_provider->color(n->app_id) : OS_C_LINE;
    const char *appnm = (s_provider && s_provider->name) ? s_provider->name(n->app_id) : n->app_id;

    lv_obj_t *card = lv_obj_create(panel);
    lv_obj_set_width(card, LV_PCT(100));
    lv_obj_set_height(card, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(card, lv_color_hex(OS_C_CARD), LV_PART_MAIN);
    lv_obj_set_style_border_width(card, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(card, 12, LV_PART_MAIN);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_all(card, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_column(card, 10, LV_PART_MAIN);
    lv_obj_set_scrollable(card, false);
    lv_obj_set_user_data(card, n);
    lv_obj_add_event_cb(card, row_cb, LV_EVENT_CLICKED, n->app_id);
    /* Without clearing the flag the swipe would be delivered to the layer, not
     * to this card -- see the note where the shade is built. */
    lv_obj_set_gesture_bubble(card, false);
    lv_obj_add_event_cb(card, card_gesture_cb, LV_EVENT_GESTURE, NULL);

    lv_obj_t *badge = lv_obj_create(card);
    lv_obj_set_size(badge, 38, 38);
    lv_obj_set_style_radius(badge, 10, LV_PART_MAIN);
    lv_obj_set_style_bg_color(badge, lv_color_hex(color), LV_PART_MAIN);
    lv_obj_set_style_border_width(badge, 0, LV_PART_MAIN);
    lv_obj_set_clickable(badge, false);
    lv_obj_set_scrollable(badge, false);
    /* 20 px, not the launcher's 28: the badge is 38 px and LVGL fonts are
     * fixed-size bitmaps, so the larger face would overflow it. */
    lv_obj_t *sym = os_glyph_create(badge, icon ? icon : AETHER_SYM_BELL, icon_img, &aether_icons_20, OS_C_WHITE);
    lv_obj_center(sym);

    lv_obj_t *col = lv_obj_create(card);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(col, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(col, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(col, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(col, 2, LV_PART_MAIN);
    lv_obj_set_clickable(col, false);
    lv_obj_set_scrollable(col, false);

    lv_obj_t *app = lv_label_create(col);
    lv_label_set_text(app, appnm);
    lv_obj_set_style_text_color(app, lv_color_hex(OS_C_DIM), LV_PART_MAIN);

    lv_obj_t *title = lv_label_create(col);
    lv_label_set_text(title, n->title);
    lv_obj_set_style_text_color(title, lv_color_hex(OS_C_WHITE), LV_PART_MAIN);

    if (n->body[0] != '\0') {
        lv_obj_t *body = lv_label_create(col);
        lv_label_set_text(body, n->body);
        lv_obj_set_style_text_color(body, lv_color_hex(OS_C_TEXT), LV_PART_MAIN);
        lv_label_set_long_mode(body, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(body, LV_PCT(100));
    }
    if (n->action[0] != '\0') {
        lv_obj_t *b = lv_button_create(col);
        lv_obj_set_size(b, LV_SIZE_CONTENT, OS_TOUCH_FLOOR);
        lv_obj_set_style_margin_top(b, OS_TOUCH_GAP, LV_PART_MAIN);
        lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(b, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(b, 32, LV_PART_MAIN);
        lv_obj_set_style_bg_color(b, lv_color_hex(OS_C_BTN), LV_PART_MAIN);
        lv_obj_add_event_cb(b, action_cb, LV_EVENT_CLICKED, n);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, n->action);
        lv_obj_set_style_text_font(l, &aether_font_26, LV_PART_MAIN);
        lv_obj_set_style_text_color(l, lv_color_hex(OS_C_WHITE), LV_PART_MAIN);
        lv_obj_center(l);
    }
}

void os_notify_close_shade(void)
{
    /* Idempotent, so a caller that does not know whether the shade is up can
     * just ask. close_shade() already returns immediately when it is not. */
    os_ui_lock();
    close_shade();
    os_ui_unlock();
}

void os_notify_toggle_shade(void)
{
    /* The status bar opens it, so the status bar should close it -- having to
     * find a bare patch of backdrop was the only way out before. */
    if (s_shade != NULL) {
        lv_async_call(close_async, NULL);
        return;
    }
    os_notify_open_shade();
}

/* Close and rebuild, rather than trying to re-lay-out in place: the shade is
 * built top-down from the display size in a dozen places, and one rebuild is
 * both simpler and exactly what open already does correctly. Async because this
 * is called from a layout callback, and deleting the object being laid out is
 * not something to do from inside the pass that is walking it. */
static void reopen_async(void *p)
{
    (void)p;
    if (s_shade == NULL) {
        return;
    }
    close_shade();
    os_notify_open_shade();
}

void os_notify_reflow_shade(void)
{
    if (s_shade != NULL) {
        lv_async_call(reopen_async, NULL);
    }
}

void os_notify_open_shade(void)
{
    if (s_locked || s_shade != NULL) {
        return;
    }
    s_unread = 0;
    for (int i = 0; i < s_count; i++) {
        int idx = (s_head - 1 - i + OS_NOTE_MAX) % OS_NOTE_MAX;
        s_notes[idx].unread = false;
    }

    s_shade = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_shade, LV_PCT(100), LV_PCT(100));
    /* Pin the UI font for everything in here, the control-centre tiles
     * included. lv_layer_top() does not inherit the display theme's font, so
     * without this the shade falls back to LVGL's Montserrat, which carries no
     * Latin-1 — and "Bloq. rotação" came out with two empty boxes in it. */
    lv_obj_set_style_text_font(s_shade, &aether_font_16, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_shade, lv_color_hex(OS_C_BG), LV_PART_MAIN);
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
    lv_obj_set_gesture_bubble(s_shade, false);
    lv_obj_add_event_cb(s_shade, shade_gesture_cb, LV_EVENT_GESTURE, NULL);
    lv_obj_add_event_cb(s_shade, backdrop_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *panel = lv_obj_create(s_shade);
    bool wide = lv_display_get_horizontal_resolution(NULL) > lv_display_get_vertical_resolution(NULL);
    lv_obj_set_size(panel, LV_PCT(100), LV_PCT(74));
    lv_obj_align(panel, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_color(panel, lv_color_hex(OS_C_WELL), LV_PART_MAIN);
    lv_obj_set_style_border_width(panel, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(panel, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(panel, 12, LV_PART_MAIN);
    lv_obj_set_flex_flow(panel, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(panel, 8, LV_PART_MAIN);

    /* A strip along the top that closes the shade. Tapping up there is the
     * reflex -- it is where the status bar was before the shade covered it --
     * and hunting for a bare patch of backdrop was the alternative. */
    lv_obj_t *grip = lv_obj_create(panel);
    lv_obj_set_width(grip, LV_PCT(100));
    lv_obj_set_height(grip, 34);
    lv_obj_set_style_bg_opa(grip, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(grip, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(grip, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(grip, false);
    lv_obj_add_event_cb(grip, backdrop_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *hint = lv_label_create(grip);
    lv_label_set_text(hint, LV_SYMBOL_UP);   /* swipe up, or tap here */
    lv_obj_center(hint);
    /* The grip is where the V1 TFT's camera hole is: grow it past the hole
     * and put the arrow at its lower end, where it can be seen. */
    if (os_ui_cutout_top() > 0) {
        lv_obj_set_height(grip, os_ui_cutout_top() - 12);
        lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, 0);
    }
    lv_obj_set_style_text_color(hint, lv_color_hex(OS_C_FAINT), LV_PART_MAIN);

    /* Quick controls (control center) at the top of the shade. */
    if (s_header_builder != NULL) {
        s_header_builder(panel);
    }
    lv_obj_update_layout(panel);
    if (wide && lv_obj_get_scroll_bottom(panel) > 0) {
        lv_obj_set_height(panel, LV_PCT(100));
        /* Keep both original full-width sliders. Spend the grip's spare
         * vertical padding on the taller media card instead. */
        lv_obj_set_style_pad_ver(panel, 0, LV_PART_MAIN);
        lv_obj_set_height(grip, 22);
    }

    /* Nothing is drawn when there is nothing: an empty space under the control
     * centre already says there are no notifications, and a line telling you so
     * is the interface talking about itself. */
    if (s_count == 0) {
        return;
    }
    for (int i = 0; i < s_count; i++) {
        int idx = (s_head - 1 - i + OS_NOTE_MAX) % OS_NOTE_MAX;
        add_row(panel, &s_notes[idx]);
    }
}

bool os_notify_update(const char *app_id, const char *title, const char *body)
{
    if (!app_id || !title) {
        return false;
    }
    bool found = false;
    os_ui_lock();
    for (int i = 0; i < s_count; i++) {
        int idx = (s_head - 1 - i + OS_NOTE_MAX) % OS_NOTE_MAX;
        if (strcmp(s_notes[idx].app_id, app_id) != 0) {
            continue;
        }
        if (strcmp(s_notes[idx].title, title) != 0) {
            continue;
        }
        strlcpy(s_notes[idx].body, body ? body : "", sizeof(s_notes[idx].body));
        s_revision++;
        found = true;
        break;
    }
    /* The shade is built when it opens and destroyed when it closes, so there
     * is nothing to redraw here: the new text is what it shows next time it is
     * pulled down. Updating a note while the shade is open and being read is a
     * coincidence, and inventing an incremental redraw for it would add a path
     * that runs almost never -- which is the kind of path that rots. */
    os_ui_unlock();
    return found;
}

void os_notify_drop(const char *app_id, const char *title)
{
    if (!app_id) {
        return;
    }
    os_ui_lock();
    drop_note(app_id, title);
    os_ui_unlock();
}

void os_notify_drop_ref(const char *app_id, const char *ref)
{
    if (!app_id || !ref || ref[0] == '\0') {
        return;
    }
    os_ui_lock();
    const int gone = drop_note_ref(app_id, ref);
    os_ui_unlock();
    /* If the shade is open while this happens, it is showing entries that no
     * longer exist. reflow reopens it from the current list. */
    if (gone > 0) {
        os_notify_reflow_shade();
    }
}

void os_notify_post(const char *app_id, os_note_level_t level, const char *title, const char *body)
{
    os_notify_post_ref(app_id, level, title, body, NULL);
}

const char *os_notify_take_ref(const char *app_id)
{
    if (app_id == NULL || s_open_ref[0] == '\0') {
        return NULL;
    }
    /* Belongs to whoever it was posted for. An app reading somebody else's
     * reference would act on an id that means nothing to it. */
    if (strcmp(s_open_app, app_id) != 0) {
        return NULL;
    }

    /* Consumed: handed back once, then gone. A reference left behind would
     * re-open the same conversation the next time this app is opened by hand,
     * which reads as the app refusing to go anywhere else. */
    static char out[OS_NOTE_REF_LEN];
    strlcpy(out, s_open_ref, sizeof out);
    s_open_ref[0] = '\0';
    s_open_app[0] = '\0';
    return out;
}

static void (*s_wake)(void);   /* os_power_wake, set by app_main */

static void post_ref(const char *app_id, os_note_level_t level, const char *title, const char *body,
    const char *ref, bool interrupt)
{
    os_ui_lock();

    /* Keep one card per conversation. Update its preview in place so each
     * incoming packet does not replay the banner, tone and vibration. Match
     * the reference, since channel titles and sender names may change. */
    if (ref != NULL && ref[0] != '\0') {
        for (int i = 0; i < s_count; i++) {
            const int idx = (s_head - 1 - i + OS_NOTE_MAX) % OS_NOTE_MAX;
            note_t *n = &s_notes[idx];
            if (strcmp(n->app_id, app_id ? app_id : "") != 0 || strcmp(n->ref, ref) != 0) {
                continue;
            }
            strlcpy(n->title, title ? title : "", sizeof n->title);
            strlcpy(n->body, body ? body : "", sizeof n->body);
            n->level = level;
#if OS_FRONT_LED_SUPPORTED
            /* A new message can reuse a card acknowledged on an earlier
             * unlock. Quiet reconciliation must never re-arm that card. */
            n->front_led_pending |= front_led_should_arm(app_id, interrupt);
            front_led_refresh();
#endif
            s_revision++;
            os_ui_unlock();
            os_notify_reflow_shade();
            return;
        }
    }

    note_t *slot = &s_notes[s_head];
    if (s_count == OS_NOTE_MAX && slot->unread) {
        s_unread--;
    }
    /* Zero is reserved. Wrap also avoids the identities still in the ring. */
    bool collision;
    do {
        if (++s_next_id == 0) {
            ++s_next_id;
        }
        collision = false;
        for (int i = 0; i < s_count; i++) {
            int idx = (s_head - 1 - i + OS_NOTE_MAX) % OS_NOTE_MAX;
            if (s_notes[idx].id == s_next_id) {
                collision = true;
            }
        }
    } while (collision);
    slot->id = s_next_id;
    slot->level = level;
    slot->unread = true;
    strlcpy(slot->app_id, app_id ? app_id : "", sizeof(slot->app_id));
    strlcpy(slot->title, title ? title : "", sizeof(slot->title));
    strlcpy(slot->body, body ? body : "", sizeof(slot->body));
    strlcpy(slot->ref, ref ? ref : "", sizeof(slot->ref));
    slot->action[0] = '\0';
    slot->on_action = NULL;
    s_head = (s_head + 1) % OS_NOTE_MAX;
    if (s_count < OS_NOTE_MAX) {
        s_count++;
    }
    s_unread++;
    s_revision++;
    /* Still counted, still in the shade — see the note on mute above. Only the
     * two things that interrupt are skipped. */
    const bool quiet = os_notify_app_muted(slot->app_id);
#if OS_FRONT_LED_SUPPORTED
    slot->front_led_pending = !quiet && interrupt && (s_locked || !os_front_led_screen_is_on());
    front_led_refresh();
#endif
    if (!quiet && interrupt) {
        banner_show(slot);
    }
    os_ui_unlock();

    /* Outside the UI lock: os_haptic talks I2C and the tone starts a task,
     * and neither should be done holding the lock the screen redraws under.
     *
     * IT NEVER MADE A SOUND. Three modes of a ringer were offered in Settings
     * and in the control centre, the tone existed, and the only two callers of
     * it were the timer and the alarm clock -- so "Sonido" and "Vibración"
     * were the same setting for every notification this OS produces, and the
     * only way to tell them apart was to set a timer.
     *
     * Each half asks the ringer for itself: os_audio_notify() plays only where
     * sound is allowed and os_haptic_alert() buzzes only where vibration is,
     * which is what makes "sound, no buzz" a mode that can exist at all. */
    if (!quiet && interrupt) {
        os_audio_notify();
        os_haptic_alert();
        /* AND THE SCREEN COMES ON, as it does on any phone. Measured on V1,
         *: a Remote ID "new aircraft" with the screen off beeped and
         * buzzed into a dark device, the banner gone before anyone could look.
         * os_power_wake() re-locks through its wake hook when a lock is set, so
         * the notification lands on the lock screen, not on an open device.
         * Only when it interrupts: a muted app or a quiet update stays dark.
         * A hook, not a call: os_power sits above os_core, which needs this
         * component, and the dependency would close a cycle that broke the
         * link order. app_main connects it. */
        if (s_wake) {
            s_wake();
        }
    }
}

void os_notify_set_wake(void (*wake)(void))
{
    s_wake = wake;
}

void os_notify_post_ref(
    const char *app_id, os_note_level_t level, const char *title, const char *body, const char *ref)
{
    post_ref(app_id, level, title, body, ref, true);
}

void os_notify_post_ref_quiet(
    const char *app_id, os_note_level_t level, const char *title, const char *body, const char *ref)
{
    post_ref(app_id, level, title, body, ref, false);
}

void os_notify_post_action(const char *app_id, const char *title, const char *body, const char *ref,
    const char *action, void (*on_action)(void))
{
    os_ui_lock();
    post_ref(app_id, OS_NOTE_INFO, title, body, ref, false);
    for (int i = 0; i < s_count; i++) {
        note_t *n = &s_notes[(s_head - 1 - i + OS_NOTE_MAX) % OS_NOTE_MAX];
        if (strcmp(n->app_id, app_id) == 0 && strcmp(n->ref, ref) == 0) {
            strlcpy(n->action, action, sizeof n->action);
            n->on_action = on_action;
            break;
        }
    }
    os_ui_unlock();
    os_notify_reflow_shade();
}
