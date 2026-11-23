/* Continuous map zoom: which tile level and edge draw a given world width.
 * Expected values are worked by hand from world = edge * 2^level. */
#include "maps_zoom.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>

static void expect(double world, int minimum, int start, int level, int edge)
{
    int z = start, e = 0;
    maps_zoom_resolve(world, minimum, &z, &e);
    if (z != level || e != edge) {
        printf("world %.1f from z%d: got z%d e%d, want z%d e%d\n", world, start, z, e, level, edge);
        assert(0);
    }
}

int main(void)
{
    const double z14 = 256.0 * 16384;
    expect(z14, 544, 14, 14, 256);              /* 1:1 stays put */
    expect(z14 * 1.5, 544, 14, 14, 384);        /* 384 <= 424: magnify */
    expect(z14 * 1.625, 544, 14, 14, 416);
    expect(z14 * 2.0, 544, 14, 15, 256);        /* 512 > 424: next level */
    expect(z14 * 1.75, 544, 14, 15, 224);       /* 448 > 424 -> 224 */
    /* Hysteresis: 208 px at z15 is above 200, so it does not drop back. */
    expect(z14 * 1.625, 544, 15, 15, 208);
    expect(z14 * 1.5, 544, 15, 14, 384);        /* 192 < 200 -> 384 at z14 */
    expect(z14 * 0.8, 544, 14, 14, 208);        /* 204.8 -> 208 (16 px grid) */
    expect(z14 * 0.75, 544, 14, 13, 384);       /* 192 < 200 -> z13 */
    /* The world never gets narrower than the screen's fit: 544 px at z1. */
    expect(1, 544, 14, 1, 272);
    expect(544, 544, 0, 1, 272);
    expect(INFINITY, 544, 3, 1, 272);
    /* Nor deeper than z19 at 1:1, whatever the gesture asks for. */
    expect(1e20, 544, 14, 19, 256);

    /* Every reachable scale: the edge is on the PPA's 1/16 grid, inside the
     * band, and draws the requested world to within half a grid step. */
    for (int level = 0; level <= 19; level++) {
        for (int step = 0; step <= 256; step++) {
            int z = level, e = 0;
            const double world = ldexp(200.0 + step, level);
            maps_zoom_resolve(world, 256, &z, &e);
            const double want = fmax(256.0, fmin(world, ldexp(256.0, 19)));
            assert(e % 16 == 0);
            assert(z == 0 || e >= 192);
            assert(z == 19 || e <= 432);
            assert(fabs(ldexp(e, z) - want) <= ldexp(8.0, z));
        }
    }
    puts("maps zoom: known scales, level hysteresis, limits and PPA grid pass");
    return 0;
}
