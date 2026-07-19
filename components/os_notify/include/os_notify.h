/*
 * os_notify — the single path for user notifications. Apps and services post
 * here; the manager keeps a recent-history ring, shows an unread badge on a bell
 * in the status bar, and opens a notification center when tapped.
 *
 * Per-app enable/mute + sound/haptic/LED land with os_settings (ARCHITECTURE §6);
 * for now every notification is shown.
 */
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    OS_NOTE_INFO,
    OS_NOTE_WARN,
    OS_NOTE_ALERT,
} os_note_level_t;

/* Create the status-bar bell inside `statusbar`. Call once from the shell. */
void os_notify_init(lv_obj_t *statusbar);

/* Post a notification (safe to call from any task; runs under the UI lock). */
void os_notify_post(const char *app_id, os_note_level_t level,
                    const char *title, const char *body);

#ifdef __cplusplus
}
#endif
