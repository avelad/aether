#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    double metres;
    uint16_t pixels;
    char label[24];
} maps_scale_bar_t;

typedef struct {
    double metres_per_pixel;
    maps_scale_bar_t metric, imperial;
} maps_scale_t;

/* Local horizontal ground distance in spherical Web Mercator (EPSG:3857).
 * pixels_per_tile is the tile's edge on screen: the fitted world tile at z0
 * and a continuous zoom's scaled tiles (64 px and up). Each bar selects an
 * independent 1/2/5 distance that fits max_pixels; symbols are m/km and ft/mi. */
bool maps_scale_compute(double latitude, int zoom, int pixels_per_tile,
                        int max_pixels, maps_scale_t *out);
