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

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The store's field sizes. Public because os_notify_at() hands out pointers
 * into buffers of exactly these lengths, and a caller that has to copy one --
 * which every caller must, since the pointers die on the next post -- needs
 * somewhere to copy it into. */
#define OS_NOTE_ID_LEN    20
#define OS_NOTE_TITLE_LEN 48
#define OS_NOTE_BODY_LEN  256
/* Long enough for a channel name and a message id together, and short enough
 * that OS_NOTE_MAX of them is not worth thinking about. */
#define OS_NOTE_REF_LEN 40

typedef enum {
    OS_NOTE_INFO,
    OS_NOTE_WARN,
    OS_NOTE_ALERT,
} os_note_level_t;

typedef struct {
    const char *(*icon)(const char *app_id);   /* LVGL symbol, or NULL */
    uint32_t (*color)(const char *app_id);   /* icon tile colour     */
    const char *(*name)(const char *app_id);    /* app display name     */
    void (*open)(const char *app_id);    /* bring the app forward */
    const void *(*icon_img)(const char *app_id); /* image in place of icon, or NULL (os_glyph.h) */
} os_notify_provider_t;

/* Install the shell's app resolver/opener (call once at startup). */
void os_notify_set_provider(const os_notify_provider_t *provider);

/* Install a builder for the quick-controls header shown at the top of the shade
 * (the control center — os_ctrl). Optional. */
void os_notify_set_header_builder(void (*builder)(lv_obj_t *parent));

/* What turns the screen on when a notification interrupts. app_main passes
 * os_power_wake; os_notify cannot call it directly without a dependency cycle
 * (os_power -> os_powermenu -> os_core -> os_notify). */
void os_notify_set_wake(void (*wake)(void));

/* Post a notification (safe from any task; runs under the UI lock). */
void os_notify_post(const char *app_id, os_note_level_t level, const char *title, const char *body);

/* The same, carrying a reference the app gets back when this notification is
 * opened.
 *
 * Tapping a notification brings its app forward, which for a Calendar reminder
 * or a mesh message is only half an answer: the app then has to guess which
 * event or which conversation was meant, and it cannot. `ref` is an opaque
 * string — a message id, an event uid, a channel name — that the OS stores
 * beside the notification and hands back through os_notify_take_ref() when the
 * app comes forward. Nothing here interprets it.
 *
 * It is CONSUMED on read, so it fires once. An app opened from the launcher
 * rather than from a notification gets NULL and shows whatever it normally
 * shows, which is the behaviour that must not regress. */
void os_notify_post_ref(
    const char *app_id, os_note_level_t level, const char *title, const char *body, const char *ref);
/* Reconcile an existing unread state without a new banner, tone or vibration. */
void os_notify_post_ref_quiet(
    const char *app_id, os_note_level_t level, const char *title, const char *body, const char *ref);

/* A quiet one with a button, for something that goes on until it is stopped.
 * `ref` names it: posting it again changes its text, os_notify_drop_ref()
 * removes it, which the poster does when it is over. `on_action` runs on the
 * LVGL task and must outlive the notification. */
void os_notify_post_action(const char *app_id, const char *title, const char *body, const char *ref,
    const char *action, void (*on_action)(void));

/* The reference of the notification that just opened this app, or NULL.
 *
 * Call it once, early, in the app's create path. Reading it clears it: a
 * reference left lying around would re-open the same conversation the next time
 * the app is opened by hand, which looks like the app refusing to go anywhere
 * else. */
const char *os_notify_take_ref(const char *app_id);

/* Change the body of a notification already posted, in place.
 *
 * For a line that goes stale while it sits there: a calendar reminder saying
 * "in 15 minutes" is wrong five minutes later. Posting again would stack a
 * second copy AND slide the banner in again, which for a countdown means a
 * banner a minute -- so this replaces the text where it is, silently, keeping
 * its position in the shade and not touching the unread count.
 *
 * Matched on app id and title, so the title has to be the stable part.
 * Returns false when there is no such notification, which is the ordinary
 * answer once the user has swiped it away. */
bool os_notify_update(const char *app_id, const char *title, const char *body);

/* Remove one. The event has passed, the reminder has served its purpose, and a
 * shade that only ever grows is a shade nobody reads. */
void os_notify_drop(const char *app_id, const char *title);

/* Drop every notification from `app_id` carrying this reference.
 *
 * The counterpart to os_notify_post_ref(), and the way an app says "the user
 * has now seen this". Opening a conversation should clear its notification
 * whether or not that is HOW it was opened -- going to the app directly and
 * reading a thread leaves nothing new to be told about, and a notification
 * that survives being read is one nobody trusts afterwards.
 *
 * By reference rather than by title because a channel's notifications carry
 * the sender's name as the title: five people talking is five titles and one
 * conversation, and only the reference identifies the conversation. */
void os_notify_drop_ref(const char *app_id, const char *ref);

/* Pull the notification shade down. */
void os_notify_open_shade(void);

/* Open it, or close it if it is already open. */
void os_notify_toggle_shade(void);

/* Put it away. Does nothing when it is not open, so anything that is about to
 * take the user somewhere else may call it without checking first. */
void os_notify_close_shade(void);

/* Rebuild the shade at the current display size, if it is open.
 *
 * The shade is built when it is opened and never re-laid-out, so rotating the
 * device with the control centre showing would leave it in the previous
 * orientation's geometry. os_core calls this from its rotation reflow. */
void os_notify_reflow_shade(void);

/* --- banner ----------------------------------------------------------------
 *
 * A posted notification also slides in at the top of the screen. Exactly one
 * exists at a time: a new one replaces whatever is showing rather than stacking,
 * because a stack of banners covers the app you are trying to use.
 *
 * Tap opens the app and dismisses; a leftward swipe just dismisses; otherwise it
 * goes on its own after os_notify_banner_seconds(), or at once when its
 * notification is dropped.
 */
int os_notify_banner_seconds(void);        /* 0 disables banners entirely */
void os_notify_set_banner_seconds(int s);   /* persisted */

/* ---- reading what is stored, for a screen that is not the shade ----
 *
 * The lock screen needs the notifications themselves, not only how many are
 * unread.
 *
 * WHAT A LOCKED DEVICE MAY SHOW IS NOT DECIDED HERE. This hands over title and
 * body; whether a stranger gets to read the body is the lock screen's
 * judgement, because it is the only code that knows whether a PIN is set. Said
 * plainly because a future caller will be tempted to print both. */
typedef struct {
    uint32_t id;       /* stable identity, never a ring index */
    const char *app_id;
    const char *title;
    const char *body;
    const char *ref;      /* what the app gets back if this is opened */
    os_note_level_t level;
} os_note_view_t;

/* How many are stored. Not the unread count -- that one resets when the shade
 * is pulled down and this does not. */
int os_notify_count(void);

/* Read under the UI lock, just like at(). Changes on post/update/removal. */
uint32_t os_notify_revision(void);
/* Activate exactly this stored entry; false if gone or still locked. */
bool os_notify_activate_id(uint32_t id);
/* Lock owns this policy. Closes existing banners/shade and blocks opening
 * notifications until unlock, without discarding or silencing them. */
void os_notify_set_locked(bool locked);

/* The `index`-th stored notification, NEWEST FIRST. False when out of range.
 *
 * The pointers are INTO THE STORE and stay valid only until the next post or
 * drop. Copy anything that has to outlive the call; a screen built from these
 * and left standing while a message arrives is reading freed meaning. */
bool os_notify_at(int index, os_note_view_t *out);

/* The app's display name, icon and colour for a notification -- what the shell
 * resolver returns, or sensible fallbacks. Exposed so a screen that draws
 * notifications outside the shade renders them the same way it does. */
const char *os_notify_app_name(const char *app_id);
uint32_t os_notify_app_color(const char *app_id);

/* Act on the `index`-th notification exactly as tapping its card does:
 * publish its reference for the app to read, remove it, and ask the shell to
 * bring that app forward.
 *
 * Exists so the lock screen does not reimplement any of that. It is three
 * steps in a specific order -- the reference has to be published BEFORE the
 * app is opened, because the app reads it in its create path, which runs
 * inside the open call -- and one copy of that order is enough. */
void os_notify_activate(int index);

/* Unread count (for a status-bar indicator). Cleared when the shade opens. */
int os_notify_unread(void);

/* Per-app silence, persisted.
 *
 * MUTED MEANS QUIET, NOT GONE: the notification still reaches the shade and
 * still counts as unread; what it loses is the banner and the buzz. The things
 * that notify here include an aircraft overhead and a tracker following you,
 * and turning off interruptions is not the same decision as choosing not to be
 * told. Settings says this on screen, because a switch labelled only "mute"
 * would be read the other way. */
bool os_notify_app_muted(const char *app_id);
void os_notify_set_app_muted(const char *app_id, bool muted);

#ifdef __cplusplus
}
#endif
