/*
 * os_map.h and os_map_layers.h: an app's points on Maps.
 *
 * The layer is a file beside the app's own data, OS_APPDATA_DIR "/<id>/.map":
 * an app cannot name it (os_appdata.h refuses a leading '.'), and deleting
 * the app's data deletes it. Maps reads the files when it opens, so nothing
 * is held here but what the next app to open was asked for.
 */
#include <stdio.h>
#include <string.h>

#include "board.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "lvgl.h"
#include "os_core.h"

#include "appload_data.h"
#include "appload_mapfile.h"
#include "appload_private.h"
#include "os_map.h"
#include "os_map_layers.h"
#include "os_palette.h"

static const char *TAG = "appload";

typedef struct {
    char app[APPLOAD_ID_MAX]; /* "" = nothing asked for */
    char id[sizeof((os_map_point_t *)0)->id];
} ask_t;

static ask_t s_wanted; /* on Maps, by an app */
static ask_t s_opened; /* in an app, by Maps */

static bool map_path(const char *app, char *out, size_t cap)
{
    char dir[APPLOAD_DATA_PATH_MAX];
    if (!appload_data_dir(app, dir, sizeof dir)) {
        return false;
    }
    const int n = snprintf(out, cap, "%s/.map", dir);
    return n > 0 && (size_t)n < cap;
}

/* --- the app's side -------------------------------------------------------- */

int os_map_put(const os_map_point_t *points, size_t count, size_t point_size)
{
    char path[APPLOAD_DATA_PATH_MAX];
    if (count > OS_MAP_POINTS_MAX || (count && (!points || !point_size)) || !board_sd_mounted() ||
        !map_path(appload_running_id(), path, sizeof path)) {
        return -1;
    }
    if (count == 0) {
        return appload_data_remove_file(path) ? 0 : -1;
    }
    uint8_t *file = heap_caps_malloc(APPLOAD_MAPFILE_MAX, MALLOC_CAP_SPIRAM);
    if (!file) {
        return -1;
    }
    size_t kept = 0;
    const size_t len = appload_mapfile_encode(points, count, point_size, file, APPLOAD_MAPFILE_MAX, &kept);
    const bool ok = len && appload_data_write_file(path, file, len);
    heap_caps_free(file);
    if (!ok) {
        ESP_LOGW(TAG, "%s: map points not written", appload_running_id());
        return -1;
    }
    return (int)kept;
}

/* Maps opens from here and not from the app's call: opening it unloads the
 * app, and the call returns into the app's code. */
static void open_maps(void *arg)
{
    (void)arg;
    os_app_open("maps");
    if (strcmp(os_app_current(), "maps") != 0) {
        s_wanted.app[0] = '\0';
    }
}

bool os_map_open(const char *id)
{
    const char *app = appload_running_id();
    if (!app || !board_sd_mounted() || !os_app_find("maps")) {
        return false;
    }
    strlcpy(s_wanted.app, app, sizeof s_wanted.app);
    strlcpy(s_wanted.id, id ? id : "", sizeof s_wanted.id);
    return lv_async_call(open_maps, NULL) == LV_RESULT_OK;
}

/* Hands an ask over once. */
static bool take(ask_t *a, char *id, size_t cap)
{
    if (!a->app[0]) {
        return false;
    }
    if (id && cap) {
        strlcpy(id, a->id, cap);
    }
    a->app[0] = '\0';
    return true;
}

bool os_map_opened(char *id, size_t cap)
{
    const char *app = appload_running_id();
    return app && strcmp(app, s_opened.app) == 0 && take(&s_opened, id, cap);
}

/* --- Maps' side ------------------------------------------------------------- */

static bool layer_read(const char *app, uint8_t *file, os_map_layer_t *l)
{
    char path[APPLOAD_DATA_PATH_MAX];
    if (!map_path(app, path, sizeof path)) {
        return false;
    }
    const int len = appload_data_read_file(path, file, APPLOAD_MAPFILE_MAX);
    const size_t count = len > 0 ? appload_mapfile_count(file, (size_t)len) : 0;
    if (count == 0 || count > OS_MAP_POINTS_MAX) {
        return false;
    }
    l->points = heap_caps_malloc(count * sizeof *l->points, MALLOC_CAP_SPIRAM);
    if (!l->points) {
        return false;
    }
    l->count = appload_mapfile_decode(file, (size_t)len, l->points, count);
    if (l->count == 0) {
        ESP_LOGW(TAG, "%s: damaged, left out", path);
        heap_caps_free(l->points);
        l->points = NULL;
        return false;
    }
    for (size_t i = 0; i < l->count; i++) {
        l->newest = l->points[i].heard > l->newest ? l->points[i].heard : l->newest;
    }
    return true;
}

size_t os_map_layers_load(os_map_layer_t **out)
{
    *out = NULL;
    const size_t apps = os_appload_count();
    if (!apps || !board_sd_mounted()) {
        return 0;
    }
    uint8_t *file = heap_caps_malloc(APPLOAD_MAPFILE_MAX, MALLOC_CAP_SPIRAM);
    os_map_layer_t *layers = heap_caps_calloc(apps, sizeof *layers, MALLOC_CAP_SPIRAM);
    size_t n = 0;
    for (size_t i = 0; file && layers && i < apps; i++) {
        os_appload_info_t info;
        if (os_appload_info(i, &info) && layer_read(info.id, file, &layers[n])) {
            os_map_layer_t *l = &layers[n++];
            strlcpy(l->app, info.id, sizeof l->app);
            strlcpy(l->name, info.name, sizeof l->name);
            l->color = info.color ? info.color : OS_C_DIM;
        }
    }
    heap_caps_free(file);
    if (n == 0) {
        heap_caps_free(layers);
        return 0;
    }
    *out = layers;
    return n;
}

void os_map_layers_free(os_map_layer_t *layers, size_t count)
{
    for (size_t i = 0; layers && i < count; i++) {
        heap_caps_free(layers[i].points);
    }
    heap_caps_free(layers);
}

bool os_map_layers_wanted(char *app, size_t app_cap, char *id, size_t id_cap)
{
    strlcpy(app, s_wanted.app, app_cap);
    return take(&s_wanted, id, id_cap);
}

bool os_map_layers_open_app(const char *app, const char *id)
{
    strlcpy(s_opened.app, id ? app : "", sizeof s_opened.app);
    strlcpy(s_opened.id, id ? id : "", sizeof s_opened.id);
    char want[APPLOAD_ID_MAX];
    strlcpy(want, app, sizeof want); /* the caller's string may be Maps', which closes */
    os_app_open(want);
    s_opened.app[0] = '\0';
    return strcmp(os_app_current(), want) == 0;
}
