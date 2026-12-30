/* os_appload's internal seams: the manifest, the loader backend, executable
 * memory, resource tracking and the export table. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "aether/app.h"
#include "os_appload.h"
#include "os_i18n.h"

#define APPLOAD_ROOT     OS_APPLOAD_DIR
#define APPLOAD_ID_MAX   32
#define APPLOAD_NAME_MAX 32
#define APPLOAD_DESC_MAX 160
#define APPLOAD_VER_MAX  16
#define APPLOAD_CAPS_MAX 8

/* One app's manifest.json, as parsed (appload_manifest.c). */
typedef struct {
    char id[APPLOAD_ID_MAX];
    char version[APPLOAD_VER_MAX];
    uint32_t api;                                  /* (major << 16) | minor */
    char name[OS_LANG_COUNT][APPLOAD_NAME_MAX];    /* "" falls back to English */
    char desc[OS_LANG_COUNT][APPLOAD_DESC_MAX];
    uint32_t color;                                /* 0xRRGGBB, 0 = default */
    char requires[APPLOAD_CAPS_MAX][16];           /* os_caps names, all needed */
    int requires_count;
    char uses[APPLOAD_CAPS_MAX][16];               /* os_caps names it does without */
    int uses_count;
} appload_manifest_t;

/* Parses `json` (NUL-terminated) into `m`. On failure returns false and puts
 * the reason in `err`. Pure: no I/O, so host tests run it. */
bool appload_manifest_parse(const char *json, appload_manifest_t *m, char *err, size_t cap);

/* --- capabilities (appload_caps.c) ----------------------------------------- */

bool appload_cap_known(const char *name);
bool appload_cap_present(const char *name);
bool appload_cap_possible(const char *name);

/* --- the loader backend: ELF on the device, dlopen in the simulator ------- */

typedef enum {
    APPLOAD_OK,
    APPLOAD_E_MISSING, /* imports a name this firmware does not export */
    APPLOAD_E_BROKEN,  /* not a loadable app: damaged, wrong chip, no entry */
    APPLOAD_E_MEMORY,
} appload_err_t;

/* The app binary's name in an app's directory. */
extern const char APPLOAD_BINARY[];

/* Loads the app in `dir` and puts its descriptor in `out`. On
 * APPLOAD_E_MISSING, `missing` holds the first name that did not resolve. */
/* Load the code at [offset, offset + size) of `path` -- the whole file when
 * size is 0, as for a development directory's app.elf. */
appload_err_t appload_backend_load(const char *path, uint32_t offset, uint32_t size, const aether_app_t **out,
    char *missing, size_t cap);
void appload_backend_unload(void);

/* --- executable memory (device only, appload_exec.c) ---------------------- */

void *appload_exec_alloc(size_t n);
bool appload_exec_free(void *alias);
bool appload_exec_address_ok(const void *p, size_t size);

/* --- resource tracking (appload_track.c) ---------------------------------- */

typedef struct {
    unsigned tasks, timers, asyncs, objects, files, queues, wake_locks, radios, sockets, tls, requests,
        blocks;
    size_t block_bytes;
} appload_leftovers_t;

bool appload_track_begin(void);
void appload_track_end(appload_leftovers_t *out);

/* The app's heap, for a result the firmware hands it (appload_track.c). */
void *appapi_calloc(size_t count, size_t size);
void appapi_free(void *p);

/* --- the running app (os_appload.c) -------------------------------------- */

/* The id of the card app whose code is loaded, or NULL. */
const char *appload_running_id(void);
/* Whether its manifest names `cap`, in requires or in uses. */
bool appload_running_uses(const char *cap);

/* --- export table (generated from sdk/api_symbols.csv) -------------------- */

/* The capabilities present on this board, as a JSON array of names. */
size_t appload_caps_json(char *out, size_t cap);

extern const unsigned appload_api_version;
extern const unsigned appload_api_count;
const void *appload_api_find(const char *name);
const char *appload_api_name(unsigned i);
