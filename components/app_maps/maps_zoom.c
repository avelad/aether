#include "maps_zoom.h"
#include <math.h>

void maps_zoom_resolve(double world_pixels, int minimum_world, int *level, int *edge)
{
    const double minimum = fmax(256.0, (double)minimum_world);
    const double maximum = ldexp(256.0, MAPS_ZOOM_LEVEL_MAX);
    if (!isfinite(world_pixels)) {
        world_pixels = minimum;
    }
    world_pixels = fmax(minimum, fmin(maximum, world_pixels));

    int z = *level;
    if (z < 0) {
        z = 0;
    }
    if (z > MAPS_ZOOM_LEVEL_MAX) {
        z = MAPS_ZOOM_LEVEL_MAX;
    }
    double e = ldexp(world_pixels, -z);
    while (e > MAPS_ZOOM_EDGE_UP && z < MAPS_ZOOM_LEVEL_MAX) {
        z++;
        e *= 0.5;
    }
    while (e < MAPS_ZOOM_EDGE_DOWN && z > 0) {
        z--;
        e *= 2.0;
    }

    *level = z;
    *edge = (int)lround(e / 16.0) * 16;
}
