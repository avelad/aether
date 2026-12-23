/*
 * An Aether external app: what its ELF hands the system.
 *
 * The app is an ELF on the microSD, loaded when it is opened and unloaded
 * when it is closed. It names its callbacks with AETHER_APP(), which defines
 * the entry point (the linker's -e aether_app_entry). Name, icon, colour and
 * the hardware it needs come from its manifest, so Home can show the app
 * without loading it.
 *
 * Only the functions listed in sdk/api_symbols.csv resolve: anything else
 * fails the load with the missing name, so an app built against a newer API
 * says so instead of crashing.
 *
 * Everything runs on the LVGL task, as for a built-in app. Tasks, timers,
 * queues, files, heap blocks, wake locks and modals the app creates are
 * recorded; whatever on_destroy leaves behind is released when the app is
 * unloaded, so a forgotten timer cannot call into code that is gone.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The API this header describes. The major must equal the system's; the
 * minor must not exceed it (sdk/api_symbols.csv carries both). */
#define AETHER_API_MAJOR 1
#define AETHER_API_MINOR 5

/* The API the app is built for: its manifest's "api", which build-app.py
 * passes as AETHER_APP_API_MAJOR/MINOR, so an app that uses only 1.0's names
 * still opens on a 1.0 system when built with a newer SDK. Without them, this
 * header's own version. */
#if defined(AETHER_APP_API_MAJOR) && defined(AETHER_APP_API_MINOR)
#define AETHER_API ((AETHER_APP_API_MAJOR << 16) | AETHER_APP_API_MINOR)
#else
#define AETHER_API ((AETHER_API_MAJOR << 16) | AETHER_API_MINOR)
#endif

typedef struct {
    uint32_t api;                      /* AETHER_API: the API the app is built for */
    void (*on_create)(lv_obj_t *root); /* build the UI under root */
    void (*on_destroy)(void);          /* stop and release everything */
    void (*on_resume)(void);           /* optional: a pushed view was popped */
    bool (*on_back)(void);             /* optional: true if Back was handled */
    void (*on_home)(void);             /* optional: Home was pressed */
} aether_app_t;

/* Defines the entry point. The loader calls it once, right after loading,
 * with argv[0] pointing at where the descriptor goes. Use it once per app:
 *
 *     static const aether_app_t APP = {.api = AETHER_API, .on_create = ..., ...};
 *     AETHER_APP(APP)
 */
#define AETHER_APP(desc)                                                        \
    __attribute__((visibility("default"))) int aether_app_entry(int argc, char **argv) \
    {                                                                           \
        if (argc == 1 && argv && argv[0]) {                                     \
            /* NOLINTNEXTLINE(bugprone-casting-through-void): argv[0] carries the result's address */ \
            *(const aether_app_t **)(void *)argv[0] = &(desc);                 \
        }                                                                       \
        return 0;                                                               \
    }

#ifdef __cplusplus
}
#endif
