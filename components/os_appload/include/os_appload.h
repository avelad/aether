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
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Where the card's apps are: <id>.aeapp and development directories. A name
 * starting with '.' is not an app, so a store keeps its downloads in
 * OS_APPLOAD_DIR "/.store". */
#define OS_APPLOAD_DIR "/sdcard/apps"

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

/* How many apps from the card are registered, including ones that have left
 * the card since boot (os_appload_info() says which). */
size_t os_appload_count(void);

/* True while `id` is paused by safe mode. */
bool os_appload_paused(const char *id);

/* True when `app` is from the card and its manifest requires capability `cap`
 * (EXTERNAL-APPS.md §6); false for a built-in app. Lets the shell say which
 * apps use a piece of hardware without a list of ids. */
struct os_app;
bool os_appload_requires(const struct os_app *app, const char *cap);

/* What a package file is, before it is put where Home finds it. */
typedef enum {
    OS_APPLOAD_PKG_OK,
    OS_APPLOAD_PKG_BROKEN,    /* not a package, or no manifest or code */
    OS_APPLOAD_PKG_UNTRUSTED, /* signed by a key this firmware does not trust */
    OS_APPLOAD_PKG_TAMPERED,  /* the signature does not match the contents */
    OS_APPLOAD_PKG_OTHER_ID,  /* a valid package of another app */
} os_appload_pkg_t;

/* Checks the package at `path` the way opening it would: the signature
 * against the trusted keys, then that its manifest names app `id` and it
 * carries code. Reads the whole file; call from a worker, not the LVGL task. */
os_appload_pkg_t os_appload_check(const char *path, const char *id);

/* True when app `id` is on the card and registered; its manifest version in
 * `version` (may be NULL). Call from the LVGL task, or holding os_ui_lock(). */
bool os_appload_installed(const char *id, char *version, size_t cap);

/* True when app `id` is on the card and its manifest names capability `cap`, in
 * `requires` or in `uses`: what a store compares an update with, to say what is
 * new. LVGL task, or holding os_ui_lock(). */
bool os_appload_names(const char *id, const char *cap);

/* One app on the card, as a store lists it. The strings and the icon belong
 * to the loader: read them on the LVGL task, before the next rescan. */
typedef struct {
    const char *id;
    const char *version;
    const char *name;  /* in the current language */
    uint32_t color;    /* 0xRRGGBB, 0 = none */
    const void *icon;  /* lv_image_dsc_t of icon.png, or NULL */
    uint32_t size;     /* the package's bytes; 0 for a development directory */
    bool packaged;     /* a signed package; false: a development directory */
} os_appload_info_t;

/* App `i` of 0 .. os_appload_count() - 1, in Home's order; false for a slot
 * whose app has left the card. LVGL task, or holding os_ui_lock(). */
bool os_appload_info(size_t i, os_appload_info_t *out);

/* Deletes app `id` from the card -- its package, or its development
 * directory and everything in it -- and reads the card again, so it leaves
 * Home. Never the app that is open. Its data directory stays
 * (os_appload_remove_data). False when it is not all gone. LVGL task. */
bool os_appload_remove(const char *id);

/* True when app `id` has a data directory (os_appdata.h) on the card. */
bool os_appload_data_exists(const char *id);

/* Deletes app `id`'s data directory and everything in it, which a store
 * offers when it uninstalls the app. Not while that app is open. True when
 * it is gone. LVGL task. */
bool os_appload_remove_data(const char *id);

/* True when this firmware runs apps built against `api` ((major << 16) |
 * minor): the same major, a minor no newer than its own. */
bool os_appload_api_ok(uint32_t api);
/* `api` is of an older major than this system: the app needs a version of its
 * own, not a newer system. */
bool os_appload_api_old(uint32_t api);

/* True when capability `cap` (os_caps, EXTERNAL-APPS.md §6) is known and
 * present on this board. */
bool os_appload_cap_present(const char *cap);
/* False when the board never has it: it is known, not present, and not what the
 * keyboard expansion would bring. */
bool os_appload_cap_possible(const char *cap);

#ifdef __cplusplus
}
#endif
