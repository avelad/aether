/* Independent references: OSM's published 256 px resolution formula/table at the
 * equator (https://wiki.openstreetmap.org/wiki/Zoom_levels), its latitude-60
 * half-resolution relation, and 1 international foot=0.3048 m / mile=1609.344 m.
 * Expected distances, labels and rounded spans are fixed known answers. */
#include "maps_scale.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static void check(double latitude, int zoom, int tile_pixels, double resolution, const char *metric,
    int metric_pixels, double metric_metres, const char *imperial, int imperial_pixels,
    double imperial_metres)
{
    maps_scale_t scale;
    assert(maps_scale_compute(latitude, zoom, tile_pixels, 120, &scale));
    assert(fabs(scale.metres_per_pixel - resolution) < 1e-8);
    assert(!strcmp(scale.metric.label, metric) && scale.metric.pixels == metric_pixels);
    assert(!strcmp(scale.imperial.label, imperial) && scale.imperial.pixels == imperial_pixels);
    assert(fabs(scale.metric.metres - metric_metres) < 1e-8);
    assert(fabs(scale.imperial.metres - imperial_metres) < 1e-8);
}

int main(void)
{
    check(0, 14, 256, 9.554628535647032, "1 km", 105, 1000, "2000 ft", 64, 609.6);
    check(60, 14, 256, 4.777314267823517, "500 m", 105, 500, "1000 ft", 64, 304.8);
    check(-60, 14, 256, 4.777314267823517, "500 m", 105, 500, "1000 ft", 64, 304.8);
    check(0, 10, 256, 152.8740565703525, "10 km", 65, 10000, "10 mi", 105, 16093.44);
    check(0, 19, 256, 0.29858214173896974, "20 m", 67, 20, "100 ft", 102, 30.48);
    check(40.4168, 14, 256, 7.2743995824180026, "500 m", 69, 500, "2000 ft", 84, 609.6);
    check(0, 0, 540, 74212.99386218238, "5000 km", 67, 5000000, "5000 mi", 108, 8046720);
    check(85, 19, 256, 0.026023148334446446, "2 m", 77, 2, "10 ft", 117, 3.048);

    for (int z = 0; z <= 19; z++) {
        for (int lat = -85; lat <= 85; lat += 5) {
            maps_scale_t scale;
            assert(maps_scale_compute(lat, z, z ? 256 : 568, 120, &scale));
            assert(scale.metric.pixels > 0 && scale.metric.pixels <= 120);
            assert(scale.imperial.pixels > 0 && scale.imperial.pixels <= 120);
        /* Rounding to the nearest screen pixel changes length by <=0.5 px. */
            assert(fabs(scale.metric.pixels - scale.metric.metres / scale.metres_per_pixel) <= 0.5);
            assert(fabs(scale.imperial.pixels - scale.imperial.metres / scale.metres_per_pixel) <= 0.5);
        }
    }
    maps_scale_t scale;
    assert(maps_scale_compute(85, 19, 256, 32, &scale));
    assert(!strcmp(scale.metric.label, "0.5 m") && scale.metric.pixels == 19);
    assert(!maps_scale_compute(NAN, 14, 256, 120, &scale));
    assert(!maps_scale_compute(0, -1, 256, 120, &scale));
    assert(!maps_scale_compute(0, 20, 256, 120, &scale));
    assert(!maps_scale_compute(0, 14, 0, 120, &scale));
    assert(!maps_scale_compute(0, 14, 256, 0, &scale));
    assert(!maps_scale_compute(0, 14, 256, 120, NULL));
    puts("maps scale: known distances, latitude, zoom, fitted world and units passed");
    return 0;
}
