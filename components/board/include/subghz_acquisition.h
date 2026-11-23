/* Per-channel carrier classification, shared with independent host vectors. */
#pragma once
#include <stdbool.h>
typedef struct {
    float floor, wobble, baseline_high, margin;
    bool calibrated;
} sg_acquisition_t;
static inline void sg_acquisition_init(sg_acquisition_t *c)
{
    *c = (sg_acquisition_t){-127, 0, -127, 12, false};
}
static inline void sg_acquisition_search(sg_acquisition_t *c)
{
    float excursion = c->baseline_high - c->floor + 6;
    c->margin = excursion > 12 ? excursion : 12;
    c->calibrated = true;
}
static inline bool sg_acquisition_observe(sg_acquisition_t *c, float rssi, bool baseline)
{
    if (rssi <= -127 || rssi >= 0) {
        return false;
    }
    if (baseline && rssi > c->baseline_high) {
        c->baseline_high = rssi;
    }
    if (c->floor <= -127) {
        c->floor = rssi;
        return false;
    }
    float above = rssi - c->floor;
    float margin = 3 * c->wobble > c->margin ? 3 * c->wobble : c->margin;
    bool hit = !baseline && above > margin && (!c->calibrated || rssi > c->baseline_high + 6);
    if (!hit) {
        c->floor += above * (above < 0 ? 0.5f : 1.0f / 64);
        c->wobble += ((above < 0 ? -above : above) - c->wobble) / 16;
    } else {
        c->floor += above / 512;
    }
    return hit;
}
