#include "mesh_telemetry.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static void received(void)
{
    /* telemetry.proto: variant 7, heart_bpm=72, spO2=98, temperature=36.75.
     * IEEE-754/protobuf bytes computed independently of the production codec. */
    const uint8_t health[] = {0x3a, 9, 8, 72, 16, 98, 29, 0, 0, 0x13, 0x42};
    mesh_telemetry_report_t r;
    assert(mesh_telemetry_decode(health, sizeof health, &r));
    assert(r.variant == 7 && r.count == 3 && r.values[0].integer == 72 && r.values[1].integer == 98 &&
           r.values[2].real == 36.75f);
    assert(!strcmp(mesh_telemetry_field(7, 3)->unit, "°C"));
    assert(!mesh_telemetry_decode(health, sizeof health - 1, &r));
    const uint8_t air[] = {0x22, 5, 0x68, 0xe4, 4, 0x28, 8};
    assert(mesh_telemetry_decode(air, sizeof air, &r));
    assert(r.variant == 4 && r.count == 2 && r.values[0].integer == 612 && r.values[1].integer == 8);
    const uint8_t power[] = {0x2a, 10, 0x1d, 0, 0, 0xa0, 0x40, 0x25, 0, 0, 0x28, 0x42};
    assert(mesh_telemetry_decode(power, sizeof power, &r));
    assert(r.variant == 5 && r.count == 2 && r.values[0].field == 3 && r.values[0].real == 5 &&
           r.values[1].field == 4 && r.values[1].real == 42);
    const uint8_t empty_power[] = {0x2a, 0};
    assert(mesh_telemetry_decode(empty_power, sizeof empty_power, &r) && r.variant == 5 && !r.count);
    assert(!mesh_telemetry_store(1, 1, &r)); /* Queries are not readings. */
    const uint8_t empty_stats[] = {0x32, 0};
    assert(mesh_telemetry_decode(empty_stats, sizeof empty_stats, &r) && r.variant == 6 && r.count == 15 &&
           !r.has_fields);
    const uint8_t empty_host[] = {0x42, 0};
    assert(mesh_telemetry_decode(empty_host, sizeof empty_host, &r) && r.count == 6 && !r.has_fields);
    for (unsigned i = 0; i < r.count; i++) {
        assert(r.values[i].field != 4 && r.values[i].field != 5);
    }
    const uint8_t nan[] = {0x1a, 10, 0x0d, 0, 0, 0xc0, 0x7f, 0x15, 0, 0, 0, 0};
    assert(mesh_telemetry_decode(nan, sizeof nan, &r) && r.count == 1 && r.values[0].field == 2 &&
           r.values[0].real == 0);
    const uint8_t ambiguous[] = {0x1a, 0, 0x3a, 0};
    assert(!mesh_telemetry_decode(ambiguous, sizeof ambiguous, &r));
    const uint8_t wrong_wire[] = {0x3a, 5, 0x0d, 0, 0, 0, 0};
    assert(!mesh_telemetry_decode(wrong_wire, sizeof wrong_wire, &r));
    const uint8_t too_wide[] = {0x3a, 6, 8, 0x80, 0x80, 0x80, 0x80, 0x10};
    assert(!mesh_telemetry_decode(too_wide, sizeof too_wide, &r));
    /* Host freemem is uint64, preserving integers beyond double precision. */
    const uint8_t host[] = {0x42, 10, 0x10, 0x83, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x10};
    assert(mesh_telemetry_decode(host, sizeof host, &r) && r.values[0].integer == (UINT64_C(1) << 60) + 3);
    assert(!strcmp(mesh_telemetry_field(4, 7)->unit, "/0.1 l"));
    assert(!strcmp(mesh_telemetry_field(4, 25)->unit, "µm"));
    assert(!mesh_telemetry_field(3, 23)); /* Deprecated repeated array, not a scalar. */
    uint8_t long_text[105] = {0x42, 103, 0x4a, 101};
    memset(long_text + 4, 'a', 101);
    long_text[98] = 0xc3;
    long_text[99] = 0xb1;
    assert(mesh_telemetry_decode(long_text, sizeof long_text, &r) && r.variant == 8 && strlen(r.text) == 94);
    for (unsigned i = 0; i < sizeof health; i++) {
        assert(!mesh_telemetry_decode(health, i, &r));
    }
}

static void cache(void)
{
    const uint8_t health[] = {0x3a, 2, 8, 72};
    mesh_telemetry_report_t a, b;
    mesh_telemetry_clear();
    assert(mesh_telemetry_decode(health, sizeof health, &a));
    for (unsigned i = 0; i < MESH_TELEMETRY_REPORTS; i++) {
        assert(mesh_telemetry_store(i + 256, i + 1, &a));
    }
    assert(mesh_telemetry_snapshot(256, 7, &b) && b.heard_s == 1);
    assert(mesh_telemetry_store(256, 200, &a));
    assert(mesh_telemetry_store(999, 201, &a));
    assert(mesh_telemetry_snapshot(256, 7, &b) && b.heard_s == 200);
    assert(!mesh_telemetry_snapshot(257, 7, &b)); /* Oldest untouched report. */
    assert(!mesh_telemetry_snapshot(256, 3, &b));
    assert(!mesh_telemetry_store(MESH_NODE_BROADCAST, 3, &a));
    mesh_telemetry_clear();
    assert(!mesh_telemetry_snapshot(256, 7, &b));
}
int main(void)
{
    received();
    cache();
    puts("mesh_telemetry: independent vectors, malformed inputs and bounded cache passed");
}
