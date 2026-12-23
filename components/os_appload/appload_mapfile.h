/* A layer's file (os_map.h): pure, so host tests run it. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "os_map.h"

/* The most a layer takes: the header and OS_MAP_POINTS_MAX whole points. */
#define APPLOAD_MAPFILE_MAX (8u + OS_MAP_POINTS_MAX * (24u + 5u + sizeof(os_map_point_t)))

/* Puts the points that have an id and a valid position into `out`, `kept` of
 * them. Returns the bytes, 0 when `cap` is too small. */
size_t appload_mapfile_encode(const os_map_point_t *points, size_t count, size_t point_size, uint8_t *out,
    size_t cap, size_t *kept);

/* The points of a file, up to `max`; 0 when it is not one, or is cut short.
 * Everything that comes out is terminated, valid UTF-8 and in range,
 * whatever the bytes are. */
size_t appload_mapfile_decode(const uint8_t *in, size_t len, os_map_point_t *points, size_t max);

/* How many points a file says it has, 0 when it is not one. */
size_t appload_mapfile_count(const uint8_t *in, size_t len);

/* Copies `in` (at most `in_cap` bytes, up to its NUL) as valid UTF-8 without
 * control characters except the line break, never cutting a character. */
void appload_map_text(const char *in, size_t in_cap, char *out, size_t cap);
