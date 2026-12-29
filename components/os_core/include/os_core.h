/*
 * os_core — the minimal app framework: an app registry, a shell (top bar +
 * content area), and foreground-app switching. Apps register a descriptor and
 * build their UI under the content container when opened.
 */
#pragma once

#include "lvgl.h"
#include "os_metrics.h"
#include "os_svc.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct os_app {
    const char *id;                    /* stable slug, e.g. "compass"          */
    const char *(*name)(void);         /* localized display name (app owns i18n) */
    const char *icon;                  /* LVGL symbol, e.g. LV_SYMBOL_GPS       */
    /* An image source used in place of `icon` where set: a white glyph on
     * transparency, tinted like the symbol would be (os_glyph.h). Apps from
     * the card bring their mark this way; built-in apps leave it NULL. */
    const void *icon_img;
    uint32_t color;                 /* icon-tile accent 0xRRGGBB (0 = default) */
    bool needs_sd;              /* unavailable while no microSD is mounted */
    bool needs_gps;             /* unavailable while GPS is switched off  */
    bool needs_internet;        /* requires an IP connection via Ethernet or Wi-Fi */

    /* --- AND THE SOFT KIND, WHICH IS A DIFFERENT PROMISE ------------------
     *
     * `needs_*` is a door: the tile is dimmed (keyboard apps are hidden), the
     * app refuses to open, and if the thing goes off while somebody is inside
     * they are sent Home. That is
     * the right answer when the app is genuinely useless without it -- Files
     * with no card has nothing to list.
     *
     * `wants_*` is a request. The app opens whatever the answer is and is
     * never dimmed; it just works better with the thing on, and says so in its
     * own words, in its own screen, where the person can turn it on without
     * leaving. Switching it off does not throw anybody out.
     *
     * Maps is the case that made this necessary. It draws tiles from the card,
     * pans under a finger and plots the aircraft Remote ID hears, none of which
     * needs a position of its own -- so `needs_gps` was refusing to open a map
     * that works. What it cannot do without a fix is centre on you, and that is
     * one button's problem, not the app's.
     *
     * An app sets one or the other, never both for the same thing. */
    bool wants_gps;             /* opens either way; offers to turn it on */

    /* HIDDEN, not dimmed, when the keyboard accessory is absent. The other
     * gates dim a tile and refuse to open it; this one takes the tile off Home
     * entirely, because the hardware it needs -- the NFC chip and the sub-GHz
     * radios ride the keyboard expansion -- is not a thing the user forgot to
     * switch on, it is a board that is not plugged in. A dimmed icon for an
     * accessory nobody has is clutter; a missing one is honest. Sends the app
     * Home if the accessory is unplugged while it is open. */
    bool needs_keyboard;
    /* The same door for hardware that comes in more than one shape: when set,
     * this decides alone whether the app is on Home and may stay open, and
     * `needs_keyboard` is not consulted. Cheap and side-effect free: Home calls
     * it while it is drawn. Re-asked once a second by the gate tick, so
     * hardware that is identified after boot (the LoRa chip) brings its tile
     * in. */
    bool (*present)(void);
    /* Radios the app needs — ANY ONE of them will do. 0 means none.
     *
     * A mask rather than a flag because the answer is genuinely plural: the
     * Wi-Fi scanner lists networks from the C6's promiscuous capture OR from a
     * station scan, and the BLE scanner sees advertisements whichever mode has
     * the Bluetooth radio powered. Saying "needs Wi-Fi" would have shut the
     * scanner off exactly when Remote ID had the radio running. */
    uint32_t needs_radio;
    void (*on_create)(lv_obj_t *root); /* build UI under `root`                 */
    void (*on_destroy)(void);          /* release resources                     */
    /* Optional. Called when a pushed detail view is popped and the app's own
     * root becomes visible again.
     *
     * os_view_pop() deletes the detail view and reveals the root EXACTLY as it
     * was left — it does not re-run on_create, because that would build a
     * second copy of everything. So an app whose root shows a list of things
     * the detail view can change needs telling, or it shows a stale list: add
     * an alarm, come back, and the new one is not there. */
    void (*on_resume)(void);
    /* Optional. Home was explicitly pressed. Called before the launcher is
     * rebuilt so it can discard a remembered page without affecting reloads. */
    void (*on_home)(void);
    /* Optional. Back was pressed while THIS app owns the screen -- no detail
     * view on top of it. Return true if the app dealt with it.
     *
     * Exists for apps that navigate INSIDE one view. A file browser two folders
     * deep is somewhere the user walked to, and Back meant "up one" -- but the
     * view stack has never left depth 1, so Back closed the whole app and threw
     * the position away. Their own "up" button was the workaround, and it can
     * go now that the obvious gesture does the obvious thing.
     *
     * Only consulted at depth 1: with a detail view open, Back belongs to the
     * stack, and an app answering over it would strand the user on a screen
     * they could not leave. */
    bool (*on_back)(void);
    /* This app can raise notifications, so Settings offers a switch to silence
     * it. Declared rather than detected: an app that has not notified yet still
     * needs to be mutable BEFORE the first time it interrupts somebody, which
     * is precisely when they want the switch. */
    bool notifies;
    /* Optional, in place of `name` and `present`: the same questions, asked
     * with the descriptor. For apps registered at run time from data -- the
     * card's apps (os_appload), any number of them -- where one function per
     * app cannot be written in advance. Read through os_app_name() and
     * os_app_hardware_present(). */
    const char *(*name_for)(const struct os_app *app);
    bool (*present_for)(const struct os_app *app);
} os_app_t;

/* Register an app. The descriptor must outlive the registration. There is no
 * limit to how many: Home pages through them. */
void os_app_register(const os_app_t *app);
int os_app_count(void);
const os_app_t *os_app_at(int index);
const os_app_t *os_app_find(const char *id);
/* The app's display name in the current language: name_for, else name, else
 * its id. */
const char *os_app_name(const os_app_t *app);

/* Whether the app's hardware is here: its `present` when it has one, else the
 * keyboard when it `needs_keyboard`, else true. Home and the gates ask this. */
bool os_app_hardware_present(const os_app_t *app);

/* Build the shell and open the launcher. Call once, after os_ui_init(). */
void os_core_start(void);

/* Switch the foreground app by id (no-op if unknown). */
void os_app_open(const char *id);

/* Which app is in the foreground ("launcher" at Home). Lets a harness tell
 * "the app opened" apart from "the app refused to open", which depth alone
 * cannot: an app root and Home are both depth 1. */
const char *os_app_current(void);

/* Return to the launcher. */
void os_app_home(void);

/* Re-create the current app (e.g. to re-render after a language change). */
void os_app_reload(void);

/* Called from the service tick when a new aircraft is first heard, with the
 * key that identifies it across screens.
 *
 * Registered rather than posted from here: os_core has no string table and
 * should not grow one for a single app's event, and the notification has to
 * fire with that app CLOSED — which is the whole point of it. app_traffic
 * installs this when it registers. */
/* Register periodic work, run once a second in registration order.
 *
 * status_tick had accreted every recurring concern in the OS behind a name that
 * promised the status bar. `who` is for diagnostics only; two ticks that must
 * run in sequence are one tick, not two registrations and a hope. */
void os_core_add_tick(void (*fn)(void), const char *who);

/* The status bar's "an app accepts connections" icon. LVGL task. */
void os_core_set_serving(bool on);

void os_core_set_aircraft_notifier(void (*fn)(const char *key));

/* Called when a findable tag has been in range across a real distance — see
 * svc_trackers.h for why distance and not time. app_ble registers it, for the
 * same reason app_traffic registers the other: the string is the app's, the
 * timing is the OS's, and the alert has to fire with the app closed. */
void os_core_set_tracker_notifier(void (*fn)(const uint8_t addr[6]));

/* --- In-app navigation stack (list → detail drill-in) ---
 * An app builds its root view in on_create; from there it can push detail views.
 * The nav-bar back button and a left-edge swipe pop the top view (or, at the app
 * root, go Home). The descriptor is copied, so a stack local is fine. */
typedef struct os_view {
    void (*on_create)(lv_obj_t *root); /* build the detail UI under `root`   */
    void (*on_destroy)(void);          /* optional cleanup                   */
    bool (*on_back)(void);             /* optional cross-app return; true handled */
} os_view_t;

void os_view_push(const os_view_t *view);
void os_view_pop(void);

/* The same without asking on_back: for a screen that has done its work, such as
 * an editor that has just saved. */
void os_view_close(void);

/* An editor's on_back: `return os_view_ask(changed());`. Leaving loses what was
 * typed, so it asks first, and only when something was. */
bool os_view_ask(bool changed);

/* Draws the app again with `render` once what is running has ended: an event of an
 * object must not delete it. However often it is asked for, it is drawn once, and
 * not at all when the app closes first. */
void os_view_redraw(void (*render)(void));
bool os_view_redraw_pending(void);

/* How deep the in-app stack is: 1 at an app's own root, 2+ inside a pushed
 * detail view. Exposed so the simulator's smoke run can tell when a click has
 * taken it into a subsection, walk that screen, and come back — otherwise it
 * only ever validates each app's first screen. */
int os_view_depth(void);

/* --- The 88 px touch floor, and the one way out of it ---
 *
 * UI-DESIGN §2 puts a hard floor of 88 px (7.0 mm) on anything tappable, and
 * gives it exactly one exemption:
 *
 *   "A control that duplicates a gesture, or an action reachable elsewhere,
 *    may sit below it."
 *
 * That is a claim about WHY a control is allowed to be small, and no checker
 * can infer it from a tree. So it is DECLARED, here, on the control, by the
 * person who knows — and `--audit-touch` reports everything that has not been.
 *
 * The status bar carried exactly this exemption as a prose comment for months
 * while nothing on earth checked it. A comment is a note to a human; this is
 * the same sentence in a form that survives being forgotten. */
void os_touch_exempt(lv_obj_t *obj);
bool os_touch_is_exempt(const lv_obj_t *obj);

/* The §2 numbers live in os_metrics.h, which depends on nothing. Re-exported
 * here because every app already has os_core, and OS_ROW_MIN is wanted at
 * exactly the places os_core is. */

#ifdef __cplusplus
}
#endif
