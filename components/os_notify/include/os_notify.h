/*
 * os_notify — the single path for notifications, iOS/Android style. Apps and
 * services post here; the user pulls the shade down (swipe from the top, or tap
 * the status bar) to see them. Each notification shows the posting app's icon +
 * text and opens that app when tapped.
 *
 * To stay decoupled from os_core, the shade resolves an app's icon/colour/name
 * and opens it through a provider the shell installs at startup.
 */
#pragma once

#include <stdint.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    OS_NOTE_INFO,
    OS_NOTE_WARN,
    OS_NOTE_ALERT,
} os_note_level_t;

typedef struct {
    const char *(*icon)(const char *app_id);   /* LVGL symbol, or NULL */
    uint32_t    (*color)(const char *app_id);   /* icon tile colour     */
    const char *(*name)(const char *app_id);    /* app display name     */
    void        (*open)(const char *app_id);    /* bring the app forward */
} os_notify_provider_t;

/* Install the shell's app resolver/opener (call once at startup). */
void os_notify_set_provider(const os_notify_provider_t *provider);

/* Install a builder for the quick-controls header shown at the top of the shade
 * (the control center — os_ctrl). Optional. */
void os_notify_set_header_builder(void (*builder)(lv_obj_t *parent));

/* Post a notification (safe from any task; runs under the UI lock). */
void os_notify_post(const char *app_id, os_note_level_t level,
                    const char *title, const char *body);

/* Pull the notification shade down. */
void os_notify_open_shade(void);

/* Open it, or close it if it is already open. */
void os_notify_toggle_shade(void);

/* --- banner ----------------------------------------------------------------
 *
 * A posted notification also slides in at the top of the screen. Exactly one
 * exists at a time: a new one replaces whatever is showing rather than stacking,
 * because a stack of banners covers the app you are trying to use.
 *
 * Tap opens the app and dismisses; a leftward swipe just dismisses; otherwise it
 * goes on its own after os_notify_banner_seconds().
 */
int  os_notify_banner_seconds(void);        /* 0 disables banners entirely */
void os_notify_set_banner_seconds(int s);   /* persisted */

/* Unread count (for a status-bar indicator). Cleared when the shade opens. */
int os_notify_unread(void);

#ifdef __cplusplus
}
#endif
