/* Independent mesh.proto wire layout and spherical-distance reference cases.
 * One degree on a 6371 km sphere is 111194.9266 m (not production output). */
#include "mesh_geofence.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define NOW     1800000000u
#define PROFILE 12345u
static const uint8_t BOX[] = {0x08, 0xac, 0x02, 0x52, 0x14, 0x0d, 0xc8, 0, 0, 0, 0x15, 0x64, 0, 0, 0, 0x1d,
    0x90, 1, 0, 0, 0x25, 0x2c, 1, 0, 0, 0x58, 1, 0x60, 1, 0x68, 1};
static mesh_wp_t zone(uint32_t id)
{
    const mesh_wp_t w = {.id = id,
        .lat = 0,
        .lon = 0,
        .radius_m = 1000,
        .profile = PROFILE,
        .alerts = MESH_GF_ENABLED | MESH_GF_DEFAULT};
    return w;
}
static void sample(uint32_t node, bool self, int32_t lat, uint64_t ms)
{
    mesh_gf_position(node, self, true, PROFILE, lat, 0, 32, 0, ms, NOW);
}
static void reset(void)
{
    mesh_wps_clear();
    mesh_gf_clear();
}

static void codec(void)
{
    mesh_waypoint_t wire;
    assert(mesh_waypoint_decode(BOX, sizeof BOX, &wire));
    assert(wire.id == 300 && !wire.has_lat && !wire.has_lon && wire.has_box);
    assert(wire.box.west == 200 && wire.box.south == 100 && wire.box.east == 400 && wire.box.north == 300);
    assert(wire.notify_on_enter && wire.notify_on_exit && wire.notify_favorites_only);
    uint8_t encoded[256];
    assert(mesh_waypoint_encode(&wire, encoded, sizeof encoded) == sizeof BOX);
    assert(memcmp(encoded, BOX, sizeof BOX) == 0);
    for (size_t n = 4; n < 25; n++) {
        assert(!mesh_waypoint_decode(BOX, n, &wire));
    }
    assert(mesh_waypoint_decode(BOX, sizeof BOX, &wire));
    wire.has_lat = wire.has_lon = true;
    wire.latitude_i = 200;
    wire.longitude_i = 300;
    wire.geofence_radius = 250;
    const size_t n = mesh_waypoint_encode(&wire, encoded, sizeof encoded);
    /* Radius field 9, varint 250: literal 48 fa 01, before the nested box. */
    assert(n == sizeof BOX + 13 && encoded[13] == 0x48 && encoded[14] == 0xfa && encoded[15] == 1);
    assert(mesh_waypoint_decode(encoded, n, &wire) && wire.geofence_radius == 250 && wire.has_box);
    reset();
    assert(mesh_waypoint_decode(BOX, sizeof BOX, &wire));
    assert(mesh_wps_receive(&wire, 42, 43, 0, NOW) == MESH_WP_RX_NEW);
    mesh_wp_t *held = mesh_wps_find(300);
    assert(held && held->box_only && held->lat == 200 && held->lon == 300);
    assert(held->alerts == MESH_GF_DEFAULT); /* hostile wire flags never arm */
    assert(mesh_wps_set_alerts(300, 15, MESH_GF_SELF));
    strcpy(wire.name, "Changed");
    assert(mesh_wps_receive(&wire, 42, 43, 0, NOW) == MESH_WP_RX_UPDATED);
    assert(mesh_wps_find(300)->alerts == 15 && mesh_wps_find(300)->target == MESH_GF_SELF);
    char text[MESH_WPS_TEXT_MAX];
    assert(mesh_wps_format(text, sizeof text));
    reset();
    int bad = 0;
    assert(mesh_wps_parse(text, &bad) == 1 && bad == 0);
    held = mesh_wps_find(300);
    assert(held->box_only && held->box.west == 200 && held->alerts == 15 && held->target == MESH_GF_SELF);
    wire.box.west = 500; /* Unsupported/inverted geometry remains inspectable. */
    assert(mesh_wps_receive(&wire, 42, 43, 0, NOW) == MESH_WP_RX_UPDATED);
    assert(!mesh_wp_geometry_valid(mesh_wps_find(300)) && !(mesh_wps_find(300)->alerts & MESH_GF_ENABLED));
    assert(!mesh_wps_set_alerts(300, 15, MESH_GF_BOTH));
    assert(mesh_wps_format(text, sizeof text));
    assert(mesh_wps_parse(text, &bad) == 1 && bad == 0 && mesh_wps_find(300)->box.west == 500);
    const char *point = "W 0000012d 400000000 -30000000 0 00000000 00000000 0 0 00000000 0 0 0\tPoint\t\n";
    assert(mesh_wps_parse(point, &bad) == 1 && bad == 0);
    held = mesh_wps_find(301);
    assert(!mesh_wp_has_area(held) && !(held->alerts & MESH_GF_ENABLED) && held->profile == 0);
    static const uint8_t bad_precision[] = {0xb8, 1, 0xa0, 2}; /* field 23 = 288, cannot wrap to 32 */
    mesh_pos_t position;
    assert(!mesh_pos_decode(bad_precision, sizeof bad_precision, &position));
}

static void geometry(void)
{
    mesh_wp_t w = zone(1000);
    assert(mesh_gf_classify(&w, 0, 0, 32) == MESH_GF_INSIDE);
    assert(mesh_gf_classify(&w, 100000, 0, 32) == MESH_GF_OUTSIDE); /* 1111.949 m */
    assert(mesh_gf_classify(&w, 90000, 0, 32) == MESH_GF_UNKNOWN); /* 1000.754 m: hysteresis */
    assert(mesh_gf_classify(&w, 0, 0, 13) == MESH_GF_UNKNOWN); /* 5975 m precision cell */
    assert(mesh_gf_classify(&w, 0, 0, 33) == MESH_GF_UNKNOWN);
    w.lat = 0;
    w.lon = 1799990000;
    w.radius_m = 500;
    assert(mesh_gf_classify(&w, 0, -1799990000, 32) == MESH_GF_INSIDE); /* dateline: 222 m */
    w = zone(1000);
    w.radius_m = 0;
    w.has_box = true;
    w.box = (mesh_box_t){-100000, -100000, 100000, 100000};
    assert(mesh_gf_classify(&w, 0, 0, 32) == MESH_GF_INSIDE);
    assert(mesh_gf_classify(&w, 100000, 0, 32) == MESH_GF_UNKNOWN);
    assert(mesh_gf_classify(&w, 120000, 0, 32) == MESH_GF_OUTSIDE);
    w.radius_m = 2000; /* Union: outside box, inside circle. */
    assert(mesh_gf_classify(&w, 120000, 0, 32) == MESH_GF_INSIDE);
    w.box.west = 200000;
    w.box.east = -200000;
    assert(!mesh_wp_geometry_valid(&w));
    assert(mesh_gf_classify(&w, 0, 0, 32) == MESH_GF_UNKNOWN);
}

static void transitions(void)
{
    reset();
    mesh_wp_t w = zone(1000);
    assert(mesh_wps_put_local(&w, NOW));
    mesh_gf_event_t e;
    sample(42, false, 200000, 1000);
    assert(!mesh_gf_pop(&e));
    sample(42, false, 0, 2000);
    assert(mesh_gf_pop(&e) && e.entered && !e.self && e.zone == 1000 && e.node == 42);
    sample(42, false, 0, 3000);
    assert(!mesh_gf_pop(&e));
    sample(42, false, 90000, 4000);
    assert(!mesh_gf_pop(&e));
    sample(42, false, 200000, 5000);
    assert(mesh_gf_pop(&e) && !e.entered);
    sample(42, false, 0, 606000);
    assert(!mesh_gf_pop(&e)); /* stale becomes baseline */
    mesh_gf_suspend(false);
    sample(42, false, 200000, 607000);
    assert(!mesh_gf_pop(&e));
    sample(43, true, 200000, 608000);
    assert(!mesh_gf_pop(&e));
    sample(43, true, 0, 609000);
    assert(mesh_gf_pop(&e) && e.self && e.entered);
    sample(43, true, 200000, 615000);
    assert(!mesh_gf_pop(&e)); /* own stale threshold 5 s */
    /* Text-only edits preserve the baseline; unrelated zone edits do too. */
    w = *mesh_wps_find(1000);
    strcpy(w.name, "Camp");
    mesh_wps_put_local(&w, NOW);
    mesh_wp_t other = zone(1001);
    other.lat = 10000000;
    mesh_wps_put_local(&other, NOW);
    sample(43, true, 0, 616000);
    assert(mesh_gf_pop(&e) && e.zone == 1000 && e.entered && !mesh_gf_pop(&e));
    w.radius_m = 500;
    mesh_wps_put_local(&w, NOW);
    sample(43, true, 200000, 617000);
    assert(!mesh_gf_pop(&e));
    mesh_wps_set_alerts(1000, MESH_GF_DEFAULT, MESH_GF_BOTH);
    mesh_gf_tick(618000, NOW);
    mesh_wps_set_alerts(1000, 15, MESH_GF_BOTH);
    sample(43, true, 0, 619000);
    /* Re-armed 1000 only sets its baseline; the unrelated zone stays outside. */
    assert(!mesh_gf_pop(&e));
    assert(mesh_gf_history_count() == 4);
    assert(mesh_gf_history_at(0, &e) && e.zone == 1000);
    mesh_wps_delete(1000, NOW);
    mesh_gf_tick(620000, NOW);
    assert(!mesh_gf_pop(&e));
}

static void sources(void)
{
    reset();
    mesh_wp_t w = zone(1000);
    mesh_wps_put_local(&w, NOW);
    mesh_gf_event_t e;
    mesh_gf_position(42, false, false, PROFILE, 200000, 0, 32, 0, 1000, NOW);
    sample(42, false, 0, 2000);
    assert(!mesh_gf_pop(&e)); /* favourite first sighting */
    mesh_gf_position(42, false, true, PROFILE + 1, 200000, 0, 32, 0, 3000, NOW);
    assert(!mesh_gf_pop(&e));
    mesh_gf_position(42, false, true, PROFILE, 200000, 0, 32, NOW - 601, 4000, NOW);
    assert(!mesh_gf_pop(&e));
    mesh_gf_position(42, false, true, PROFILE, 200000, 0, 32, NOW - 10, 5000, NOW);
    assert(mesh_gf_pop(&e) && !e.entered);
    mesh_gf_position(42, false, true, PROFILE, 0, 0, 32, NOW - 11, 6000, NOW);
    assert(!mesh_gf_pop(&e));
    mesh_gf_position(42, false, true, PROFILE, 0, 0, 32, NOW - 9, 7000, NOW);
    assert(mesh_gf_pop(&e) && e.entered);
    mesh_wps_set_alerts(1000, 15, MESH_GF_SELF);
    sample(42, false, 200000, 8000);
    assert(!mesh_gf_pop(&e));
    assert(mesh_gf_wants_self(NOW));
    mesh_wps_set_alerts(1000, 15, MESH_GF_OTHERS);
    assert(!mesh_gf_wants_self(NOW));
    sample(43, true, 200000, 9000);
    assert(!mesh_gf_pop(&e));
    w = *mesh_wps_find(1000);
    w.expire_s = NOW;
    mesh_wps_put_local(&w, NOW);
    mesh_gf_tick(10000, NOW);
    sample(42, false, 0, 11000);
    assert(!mesh_gf_pop(&e));
}

static void capacity(void)
{
    reset();
    mesh_wp_t w = zone(1000);
    mesh_wps_put_local(&w, NOW);
    for (uint32_t i = 1; i <= MESH_GF_PAIRS + 1; i++) {
        sample(i, false, 0, 1000);
    }
    mesh_gf_summary_t s;
    mesh_gf_summary(1000, 1000, &s);
    assert(s.inside == MESH_GF_PAIRS && s.capacity);
    mesh_gf_tick(602000, NOW);
    sample(MESH_GF_PAIRS + 2, false, 0, 602000);
    mesh_gf_summary(1000, 602000, &s);
    assert(s.inside == 1 && !s.capacity);
    sample(8000, false, 200000, 602001); /* Forces rehash after reclaiming a full table. */
    sample(MESH_GF_PAIRS + 2, false, 200000, 602002);
    mesh_gf_event_t event;
    assert(mesh_gf_pop(&event) && event.node == MESH_GF_PAIRS + 2 && !event.entered);
    assert(!mesh_gf_pop(&event));
    mesh_gf_suspend(false);
    for (uint32_t i = 1; i <= 1000; i++) {
        sample(i, false, 0, 603000);
    }
    mesh_gf_summary(1000, 603000, &s);
    assert(s.inside == 1000);
}

static void protected_zones(void)
{
    reset();
    mesh_waypoint_t wire = {.has_lat = true, .has_lon = true, .geofence_radius = 1000};
    for (unsigned i = 0; i < MESH_WPS_MAX; i++) {
        wire.id = 1000 + i;
        assert(mesh_wps_receive(&wire, 42, 43, 0, NOW) == MESH_WP_RX_NEW);
    }
    assert(mesh_wps_set_alerts(1000, 15, MESH_GF_SELF));
    wire.id = 2000;
    assert(mesh_wps_receive(&wire, 42, 43, 0, NOW) == MESH_WP_RX_NEW);
    assert(mesh_wps_find(1000) && !mesh_wps_find(1001));
    for (int i = 0; i < mesh_wps_count(); i++) {
        assert(mesh_wps_set_alerts(mesh_wps_at(i)->id, 15, MESH_GF_SELF));
    }
    wire.id = 2001;
    assert(!mesh_wps_has_room(2001, NOW));
    assert(mesh_wps_receive(&wire, 42, 43, 0, NOW) == MESH_WP_RX_IGNORED);
}

int main(void)
{
    codec();
    geometry();
    transitions();
    sources();
    capacity();
    protected_zones();
    puts("mesh_geofence: independent wire, geometry, trust, freshness and capacity checks passed");
    return 0;
}
