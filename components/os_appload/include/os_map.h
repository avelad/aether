/*
 * os_map — an app's points on Maps (API 1.5).
 *
 * An app from the card hands Maps the places it knows; Maps draws them as a
 * layer of its own, with the app's name and colour in the Layers sheet, and a
 * card for the point that is tapped with a button back to the app. The app is
 * closed while Maps is open, so the layer is a picture of the last
 * os_map_put(), not a live one: each point carries when it was last heard and
 * Maps says how long ago that is.
 *
 * The points are kept on the card with the app's data, so the layer is there
 * after a restart without opening the app. They go with that data when it is
 * deleted, with os_map_put(NULL, 0, ...), and off the map while the app is not
 * on the card. All of it on the LVGL task.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OS_MAP_POINTS_MAX 512

typedef enum {
    OS_MAP_DOT = 0,
    OS_MAP_ANTENNA, /* a fixed station or repeater */
    OS_MAP_PERSON,
    OS_MAP_CAR,
    OS_MAP_BOAT,
    OS_MAP_AIRCRAFT,
    OS_MAP_HOUSE,
    OS_MAP_WEATHER,
    OS_MAP_FLAG,    /* an object or a place somebody marked */
    OS_MAP_WARNING,
} os_map_symbol_t;

/* Text is UTF-8; a byte sequence that is not is drawn as '?', so what came
 * over the air can go in as it is. */
typedef struct {
    char id[24];      /* the app's own key: os_map_open(), os_map_opened() */
    char name[32];    /* beside the point, and the card's title */
    char kind[32];    /* the card's first line, before the distance: "Car" */
    char via[40];     /* after how long ago it was heard: "via N0CALL-10" */
    char detail[96];  /* its last lines: "-121 dBm, 48 km/h" */
    double lat, lon;  /* degrees, north and east positive */
    int64_t heard;    /* Unix time it was last heard; 0 = not known */
    uint32_t color;   /* 0xRRGGBB; 0 = the app's */
    os_map_symbol_t symbol; /* one this system does not know is a dot */
} os_map_point_t;

/* Replaces the app's layer with these points and writes it to the card, which
 * takes about 90 ms with 512: call it when leaving for Maps or
 * closing, not for each one heard. `point_size` is sizeof(os_map_point_t).
 * A point with no id or without a valid position is left out. Returns how
 * many were kept, or -1 when nothing was written: no card, more than
 * OS_MAP_POINTS_MAX, or no memory. */
int os_map_put(const os_map_point_t *points, size_t count, size_t point_size);

/* Closes the app and opens Maps: on the point `id` with its card, or, with
 * NULL, on all of them. Returns at once and Maps opens on the next pass, so
 * put the points first. False when Maps cannot open (no card). Back returns
 * to the app. */
bool os_map_open(const char *id);

/* After the app was opened from a point's card on Maps: that point's id in
 * `id`, once. Ask in on_create. False when it was opened from anywhere
 * else. For Back to go to the map again from there, call os_map_open() with
 * the same id: the map comes back as it was left. */
bool os_map_opened(char *id, size_t cap);

#ifdef __cplusplus
}
#endif
