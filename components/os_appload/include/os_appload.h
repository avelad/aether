/*
 * os_appload — apps that live on the microSD and run as loaded code.
 *
 * Each app is a signed package, /sdcard/apps/<id>.aeapp, or a development
 * directory, /sdcard/apps/<id>/, holding manifest.json (name, description,
 * colour, API version, required capabilities), the binary (app.elf) and
 * icon.png (a white glyph on transparency, 96 x 96 at most). A package's
 * signature is checked each time it opens (docs/apps/EXTERNAL-APPS.md §3).
 * At boot every valid one is registered as an ordinary os_app_t, so Home,
 * notifications and the status bar treat it like a built-in app. Opening it
 * loads the binary; closing it unloads it, releasing whatever the app left
 * behind (sdk/include/aether/app.h).
 *
 * Safe mode: an app that restarts the device (panic or watchdog) while it is
 * opening is paused on the next boot. Opening a paused app explains why and
 * offers to open it anyway.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Applies safe mode for the last boot, then registers the card's apps.
 * Call once, after the built-in apps are registered and before
 * os_core_start(). Does nothing without a card. */
void os_appload_init(void);

/* Reads /sdcard/apps again after its files changed (the file service,
 * docs/FILE-SERVICE.md): a new app is registered, a changed one takes its new
 * manifest, code and icon, and one that is gone leaves Home. The app that is
 * open keeps what it was opened with. Home is redrawn if it is showing. Call
 * from the LVGL task, or holding os_ui_lock(). */
void os_appload_rescan(void);

/* `"api":"<major>.<minor>","caps":[...]`: the app API and the capabilities
 * present on this board, as members of a JSON object, for a store to say
 * what an app needs (docs/FILE-SERVICE.md, HELLO). Returns the length. */
size_t os_appload_describe(char *out, size_t cap);

/* How many apps from the card are registered. */
size_t os_appload_count(void);

/* True while `id` is paused by safe mode. */
bool os_appload_paused(const char *id);

/* True when `app` is from the card and its manifest requires capability `cap`
 * (EXTERNAL-APPS.md §6); false for a built-in app. Lets the shell say which
 * apps use a piece of hardware without a list of ids. */
struct os_app;
bool os_appload_requires(const struct os_app *app, const char *cap);

#ifdef __cplusplus
}
#endif
