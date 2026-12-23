/*
 * os_map_layers — Maps' side of os_map.h: the layers of the apps on the card.
 *
 * Read when Maps opens and freed when it closes; nothing stays in memory
 * between. LVGL task.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "os_map.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char app[32];  /* the app's id */
    char name[32]; /* in the current language */
    uint32_t color;
    int64_t newest; /* the latest `heard`, 0 = none has one */
    size_t count;
    os_map_point_t *points;
} os_map_layer_t;

/* The layers with points of the apps that are on the card now, in Home's
 * order. Returns how many; free with os_map_layers_free(). */
size_t os_map_layers_load(os_map_layer_t **out);
void os_map_layers_free(os_map_layer_t *layers, size_t count);

/* What os_map_open() asked for, once: the app, and the point's id or "" for
 * all of them. */
bool os_map_layers_wanted(char *app, size_t app_cap, char *id, size_t id_cap);

/* Opens `app` on point `id` (os_map_opened()). False when it did not open. */
bool os_map_layers_open_app(const char *app, const char *id);

#ifdef __cplusplus
}
#endif
