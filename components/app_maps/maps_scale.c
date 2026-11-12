#include "maps_scale.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static double nice_distance(double limit)
{
    double decade = pow(10.0, floor(log10(limit)));
    if (5.0 * decade <= limit) return 5.0 * decade;
    if (2.0 * decade <= limit) return 2.0 * decade;
    return decade;
}

static void make_bar(maps_scale_bar_t *bar, double limit, double unit_metres,
                     double metres_per_pixel, const char *symbol)
{
    double units = nice_distance(limit / unit_metres);
    bar->metres = units * unit_metres;
    bar->pixels = (uint16_t)lround(bar->metres / metres_per_pixel);
    snprintf(bar->label, sizeof bar->label, "%.6g %s", units, symbol);
}

bool maps_scale_compute(double latitude, int zoom, int pixels_per_tile,
                        int max_pixels, maps_scale_t *out)
{
    if (!out) return false;
    memset(out, 0, sizeof *out);
    if (!isfinite(latitude) || zoom < 0 || zoom > 19 || pixels_per_tile < 256 ||
        max_pixels < 32 || max_pixels > 512) return false;

    /* EPSG:3857 uses WGS84's semi-major axis, 6378137 m. Its ground resolution
     * includes cos(latitude); the Mercator square stops at +/-85.05112878 deg. */
    const double pi = 3.14159265358979323846;
    latitude = fmax(-85.05112878, fmin(85.05112878, latitude));
    out->metres_per_pixel = 2.0 * pi * 6378137.0 * cos(latitude * pi / 180.0) /
                            ((double)(1u << zoom) * pixels_per_tile);
    double limit = max_pixels * out->metres_per_pixel;
    make_bar(&out->metric, limit, limit >= 1000.0 ? 1000.0 : 1.0,
             out->metres_per_pixel, limit >= 1000.0 ? "km" : "m");
    make_bar(&out->imperial, limit, limit >= 1609.344 ? 1609.344 : 0.3048,
             out->metres_per_pixel, limit >= 1609.344 ? "mi" : "ft");
    return true;
}
