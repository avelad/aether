/* Independent RSSI traces and user actions; no expected values from the DUT. */
#include "subghz_acquisition.h"
#include "subghz_detection.h"
#include <assert.h>
#include <stdio.h>

static sg_observation_t reading(uint32_t hz, unsigned samples, unsigned hits, float rssi)
{
    return (sg_observation_t){.frequency = hz,
        .samples = samples,
        .hits = hits,
        .rssi_dbm = rssi,
        .hit_dbm = -58,
        .floor_dbm = -95};
}
int main(void)
{
    sg_acquisition_t ambient, remote;
    sg_acquisition_init(&ambient);
    sg_acquisition_init(&remote);
    /* The 927 MHz channel is stronger than the remote, but its idle trace
     * already includes the excursions. It must not count as a new press. */
    const float background[] = {-75, -74, -48, -73, -75, -49, -74, -75, -48, -73, -74, -75};
    for (unsigned i = 0; i < sizeof(background) / sizeof(background[0]); i++) {
        assert(!sg_acquisition_observe(&ambient, background[i], true));
        assert(!sg_acquisition_observe(&remote, -95, true));
    }
    sg_acquisition_search(&ambient);
    sg_acquisition_search(&remote);
    for (unsigned i = 0; i < sizeof(background) / sizeof(background[0]); i++) {
        assert(!sg_acquisition_observe(&ambient, background[i], false));
    }
    /* Later quiet troughs must not lower the recorded ambient ceiling. */
    for (unsigned i = 0; i < 12; i++) {
        assert(!sg_acquisition_observe(&ambient, -100, false));
    }
    assert(!sg_acquisition_observe(&ambient, -48, false));
    assert(sg_acquisition_observe(&remote, -58, false));
    assert(sg_acquisition_observe(&remote, -58, false));
    assert(sg_acquisition_observe(&remote, -58, false));
    assert(!sg_acquisition_observe(&remote, -95, false));
    assert(!sg_acquisition_observe(&remote, -127, false));

    sg_detection_t d;
    sg_observation_t o = reading(433920000, 10, 6, -58);
    sg_detection_begin(&d, &o, 1);
    /* Re-reading even a fresh, strong peak a hundred times is no evidence. */
    for (unsigned i = 0; i < 100; i++) {
        sg_detection_update(&d, &o, 1, i * 10);
    }
    assert(d.phase == SG_SEARCH);
    o.hits = 7;
    o.samples = 11;
    sg_detection_update(&d, &o, 1, 1000);
    assert(d.phase == SG_SEARCH);
    o.hits = 8;
    o.samples = 12;
    sg_detection_update(&d, &o, 1, 1200);
    assert(d.phase == SG_SEARCH);
    o.hits = 9;
    o.samples = 13;
    sg_detection_update(&d, &o, 1, 1400);
    assert(d.phase == SG_RELEASE);
    /* A quiet UI poll cannot stand in for distinct quiet radio observations. */
    o.rssi_dbm = -95;
    for (unsigned i = 0; i < 100; i++) {
        sg_detection_update(&d, &o, 1, 1500 + i);
    }
    assert(d.phase == SG_RELEASE);
    o.samples = 14;
    sg_detection_update(&d, &o, 1, 1600);
    o.samples = 15;
    sg_detection_update(&d, &o, 1, 1900);
    o.samples = 16;
    sg_detection_update(&d, &o, 1, 2200);
    assert(d.phase == SG_PRESS_AGAIN);
    o.rssi_dbm = -58;
    o.samples = 17;
    o.hits = 10;
    sg_detection_update(&d, &o, 1, 2400);
    o.samples = 18;
    o.hits = 11;
    sg_detection_update(&d, &o, 1, 2600);
    assert(d.phase == SG_PRESS_AGAIN);
    o.samples = 19;
    o.hits = 12;
    sg_detection_update(&d, &o, 1, 2800);
    assert(d.phase == SG_CHANNEL_READY);
    assert(d.frequency == 433920000);

    /* A stronger new interferer must be rejected if it ignores the release. */
    sg_observation_t both[] = {reading(927000000, 0, 0, -35), reading(433920000, 0, 0, -58)};
    both[0].hit_dbm = -35;
    sg_detection_begin(&d, both, 2);
    for (unsigned i = 1; i <= 3; i++) {
        both[0].samples = both[0].hits = both[1].samples = both[1].hits = i;
        sg_detection_update(&d, both, 2, i * 200);
    }
    assert(d.phase == SG_RELEASE && d.frequency == 927000000);
    for (unsigned i = 4; i <= 33; i++) {
        both[0].samples = both[0].hits = both[1].samples = both[1].hits = i;
        sg_detection_update(&d, both, 2, i * 200);
    }
    assert(d.phase == SG_SEARCH);
    for (unsigned i = 34; i <= 36; i++) {
        both[0].samples = both[0].hits = both[1].samples = both[1].hits = i;
        sg_detection_update(&d, both, 2, i * 200);
    }
    assert(d.phase == SG_RELEASE && d.frequency == 433920000);
    puts("subghz detection: all known-answer traces passed");
}
