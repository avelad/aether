#include "mesh_position.h"

#include <math.h>
#include <stddef.h>

int32_t mesh_position_truncate(int32_t coord, uint8_t precision)
{
    if (precision == 0) {
        return 0;          /* nothing should be sent at all */
    }
    if (precision >= 32) {
        return coord;
    }/* exact, and the shift below would
                                            * be undefined at 32 */

    /* Through uint32 on purpose, exactly as upstream does: shifting a negative
     * signed value is implementation-defined, and southern/western coordinates
     * are negative. Two's complement makes the masking work out the same. */
    uint32_t bits = (uint32_t)coord;
    bits &= (uint32_t)(UINT32_MAX << (32u - precision));
    bits += (uint32_t)1u << (31u - precision);   /* the middle of the bucket */
    return (int32_t)bits;
}

uint64_t mesh_position_bucket_cm(uint8_t precision)
{
    if (precision == 0 || precision >= 32) {
        return 0;
    }

    /* 2^(32 - precision) units, at 1e-7 degrees each, at 111 320 m per degree:
     *   centimetres = 2^(32-p) * 11132000 / 10^7
     * Entirely in 64 bits: 2^31 * 11132000 is far past a 32-bit product. */
    const uint64_t units = (uint64_t)1u << (32u - precision);
    return (units * 11132000ull) / 10000000ull;
}

/* One unit of Meshtastic's fixed-point degrees is 1e-7 degrees; a degree of
 * latitude is about 111 320 m. */
#define DEG_PER_UNIT  1e-7
#define M_PER_DEG_LAT 111320.0

uint32_t mesh_position_distance_m(int32_t lat1, int32_t lon1, int32_t lat2, int32_t lon2)
{
    const double dlat = ((double)lat2 - (double)lat1) * DEG_PER_UNIT;
    double dlon = ((double)lon2 - (double)lon1) * DEG_PER_UNIT;
    /* Across the antimeridian the short way round is the answer: 179.9999 and
     * -179.9999 are 20 m apart, not 360 degrees. */
    if (dlon > 180.0) {
        dlon -= 360.0;
    } else if (dlon < -180.0) {
        dlon += 360.0;
    }

    /* Longitude degrees shrink towards the poles. Taken at the midpoint so the
     * result is symmetric -- using either end would make A-to-B and B-to-A
     * differ, which is a surprise nobody needs in a node list. */
    const double mid_lat_rad = (((double)lat1 + (double)lat2) / 2.0) * DEG_PER_UNIT * M_PI / 180.0;
    const double x = dlon * cos(mid_lat_rad);

    const double m = sqrt(dlat * dlat + x * x) * M_PER_DEG_LAT;
    return (m < 0.0) ? 0u : (uint32_t)(m + 0.5);
}

bool mesh_position_should_send(const mesh_pos_when_t *cfg, bool ever_sent, int32_t last_lat, int32_t last_lon,
    uint32_t last_sent_s, int32_t lat, int32_t lon, uint32_t now_s)
{
    if (cfg == NULL) {
        return false;
    }

    /* Nothing of ours is on the mesh yet. A node with no position is invisible
     * on everyone's map, and waiting out the timer to appear is worse than one
     * packet. */
    if (!ever_sent) {
        return true;
    }

    /* Unsigned subtraction, so a clock that went backwards -- an SNTP step, a
     * GNSS fix correcting the RTC -- gives a huge elapsed time and triggers a
     * send rather than wrapping into "never again". */
    const uint32_t elapsed = now_s - last_sent_s;

    if (cfg->max_interval_s != 0 && elapsed >= cfg->max_interval_s) {
        return true;
    }

    if (!cfg->smart) {
        return false;
    }

    /* The floor is checked before the distance, not after: it is the thing that
     * stops a brisk walk transmitting continuously. */
    if (elapsed < cfg->min_interval_s) {
        return false;
    }

    return mesh_position_distance_m(last_lat, last_lon, lat, lon) >= cfg->min_distance_m;
}

uint16_t mesh_position_bearing_deg(int32_t lat1, int32_t lon1, int32_t lat2, int32_t lon2)
{
    const double rad = 3.14159265358979323846 / 180.0;
    const double p1 = lat1 * 1e-7 * rad;
    const double p2 = lat2 * 1e-7 * rad;
    /* 64-bit: two longitudes either side of the antimeridian differ by nearly
     * 2^32 in these units and the subtraction overflows an int32_t. The
     * trigonometry below is periodic, so the wrapped difference needs no
     * normalising. */
    const double dl = (double)((int64_t)lon2 - (int64_t)lon1) * 1e-7 * rad;
    const double y = sin(dl) * cos(p2);
    const double x = cos(p1) * sin(p2) - sin(p1) * cos(p2) * cos(dl);
    double deg = atan2(y, x) / rad;
    if (deg < 0) {
        deg += 360.0;
    }
    int d = (int)(deg + 0.5);
    if (d >= 360) {
        d -= 360;
    }
    return (uint16_t)d;
}

const char *mesh_position_compass8(uint16_t bearing_deg)
{
    static const char *const names[8] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
    return names[((bearing_deg % 360u) * 2u + 45u) / 90u % 8u];
}
