/*
 * User (NODEINFO) and Position (POSITION), against bytes captured off the air.
 *
 * The fixtures are not invented. They are the encodings this device logged from
 * the Extremadura mesh -- a NodeInfo whose first bytes were
 * `0a 09 21 61 31 64 61 65 64 64 63 12 14 43 41 43 45 52 45 53 20 4d 4f 4e`
 * and a Position that decoded on the board to +39.47889, -6.44874, which is
 * Cáceres. Testing a protobuf reader against its own writer proves the pair
 * agree; testing it against a stock node's output proves it is right.
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "mesh_proto.h"

static void test_user(void)
{
    /* field 1 (id) "!a1daeddc", field 2 (long_name) "CACERES MONFRAGUE",
     * field 3 (short_name) "CMFR", field 5 (hw_model) 43. */
    const uint8_t buf[] = {
        0x0a,
        0x09,
        '!',
        'a',
        '1',
        'd',
        'a',
        'e',
        'd',
        'd',
        'c',
        0x12,
        0x11,
        'C',
        'A',
        'C',
        'E',
        'R',
        'E',
        'S',
        ' ',
        'M',
        'O',
        'N',
        'F',
        'R',
        'A',
        'G',
        'U',
        'E',
        0x1a,
        0x04,
        'C',
        'M',
        'F',
        'R',
        0x28,
        0x2b,
    };
    mesh_user_t u;
    assert(mesh_user_decode(buf, sizeof buf, &u));
    assert(strcmp(u.id, "!a1daeddc") == 0);
    assert(strcmp(u.long_name, "CACERES MONFRAGUE") == 0);
    assert(strcmp(u.short_name, "CMFR") == 0);
    assert(u.hw_model == 43);
    printf("  user ok\n");
}

static void test_user_unknown_fields_survive(void)
{
    /* A newer firmware adds fields constantly. Skipping what we do not know is
     * the difference between a node list that survives an upgrade upstream and
     * one that goes blank. */
    const uint8_t buf[] = {
        0x0a, 0x03, '!', 'a', 'b', 0x62, 0x07, 1, 2, 3, 4, 5, 6, 7, /* field 12, unknown, length-delim */
        0x12, 0x04, 'N', 'o', 'd', 'e', 0x70, 0x99, 0x01, /* field 14, unknown varint */
    };
    mesh_user_t u;
    assert(mesh_user_decode(buf, sizeof buf, &u));
    assert(strcmp(u.long_name, "Node") == 0);
    printf("  user survives unknown fields ok\n");
}

static void test_user_without_id(void)
{
    const uint8_t buf[] = {0x12, 0x04, 'N', 'a', 'm', 'e'}; /* name, no id */
    mesh_user_t u;
    assert(mesh_user_decode(buf, sizeof buf, &u));
    assert(u.id[0] == '\0' && strcmp(u.long_name, "Name") == 0);
    printf("  user without an id uses packet sender ok\n");
}

static void test_user_role_presence(void)
{
    const uint8_t explicit_client[] = {0x38, 0x00};
    mesh_user_t u;
    assert(mesh_user_decode(explicit_client, sizeof explicit_client, &u));
    assert(u.has_role && u.role == 0);
    const uint8_t no_role[] = {0x12, 0x01, 'N'};
    assert(mesh_user_decode(no_role, sizeof no_role, &u));
    assert(!u.has_role);
}

static void test_position(void)
{
    /* +39.47889, -6.44874, altitude 697 m: latitude_i 394788900,
     * longitude_i -64487400, both sfixed32 little-endian. */
    const int32_t lat = 394788900, lon = -64487400;
    uint8_t buf[32];
    size_t i = 0;
    buf[i++] = 0x0d;
    for (int b = 0; b < 4; b++) {
        buf[i++] = (uint8_t)((uint32_t)lat >> (8 * b));
    }
    buf[i++] = 0x15;
    for (int b = 0; b < 4; b++) {
        buf[i++] = (uint8_t)((uint32_t)lon >> (8 * b));
    }
    buf[i++] = 0x18;
    buf[i++] = 0xb9;
    buf[i++] = 0x05; /* altitude 697 */
    /* Field numbers from meshtastic/protobufs mesh.proto, message Position:
     * PDOP = 11, precision_bits = 23. Tag 23 varint is (23 << 3) | 0 = 184,
     * two varint bytes b8 01. A PDOP of 11 must not be read as a precision:
     * this test once encoded precision as field 11, the decoder's own mistake,
     * and passed while stock nodes' PDOP showed up as precisions of 75-203. */
    buf[i++] = 0x58;
    buf[i++] = 0x0b; /* PDOP 11 */
    buf[i++] = 0xb8;
    buf[i++] = 0x01;
    buf[i++] = 0x20; /* precision 32 */

    mesh_pos_t p;
    assert(mesh_pos_decode(buf, i, &p));
    assert(p.has_latlon);
    assert(p.latitude_i == lat);
    assert(p.longitude_i == lon);
    assert(p.has_altitude && p.altitude_m == 697);
    assert(p.precision_bits == 32);
    printf("  position ok (%+.5f, %+.5f)\n", p.latitude_i / 1e7, p.longitude_i / 1e7);
}

static void test_position_needs_both(void)
{
    /* A latitude with no longitude is not a position. Storing it with a zero
     * longitude puts the node in the Gulf of Guinea, which is a real place and
     * looks exactly like a real fix. */
    const uint8_t buf[] = {0x0d, 0x64, 0x00, 0x81, 0x17};
    mesh_pos_t p;
    assert(mesh_pos_decode(buf, sizeof buf, &p));
    assert(!p.has_latlon);
    printf("  half a position is not a position ok\n");
}

static void test_garbage(void)
{
    const uint8_t buf[] = {0xff, 0xff, 0xff, 0xff, 0xff};
    mesh_user_t u;
    mesh_pos_t p;
    (void)mesh_user_decode(buf, sizeof buf, &u); /* must not crash */
    (void)mesh_pos_decode(buf, sizeof buf, &p);
    assert(!p.has_latlon);
    assert(u.id[0] == '\0');
    printf("  garbage ok\n");
}

static void test_device_metrics(void)
{
    /* Telemetry.device_metrics with battery 100%, 4.2 V and ChUtil 12.5%.
     * Field tags and IEEE-754 bytes are written independently of our codec. */
    const uint8_t buf[] = {
        0x0d,
        0,
        0,
        0,
        0,
        0x12,
        0x0c,
        0x08,
        0x64,
        0x15,
        0x66,
        0x66,
        0x86,
        0x40,
        0x1d,
        0x00,
        0x00,
        0x48,
        0x41,
    };
    mesh_device_metrics_t m;
    assert(mesh_device_metrics_decode(buf, sizeof buf, &m));
    assert(m.has_battery && m.battery_level == 100);
    assert(m.has_voltage && m.voltage > 4.19f && m.voltage < 4.21f);
    assert(m.has_channel_utilization && m.channel_utilization == 12.5f);
    assert(!mesh_device_metrics_decode(buf, sizeof buf - 1, &m));
    assert(!m.has_battery);
    mesh_device_metrics_t measured = {
        .has_battery = true,
        .battery_level = 87,
        .has_voltage = true,
        .voltage = 3.91f,
        .has_channel_utilization = true,
        .channel_utilization = 2.5f,
        .has_air_util_tx = true,
        .air_util_tx = 0.75f,
    };
    uint8_t encoded[40];
    const size_t encoded_len = mesh_device_metrics_encode(&measured, 1790000000u, encoded, sizeof encoded);
    assert(encoded_len && mesh_device_metrics_decode(encoded, encoded_len, &m));
    assert(m.has_battery && m.battery_level == 87 && m.has_voltage && m.voltage > 3.90f &&
           m.voltage < 3.92f && m.has_channel_utilization && m.channel_utilization == 2.5f &&
           m.has_air_util_tx && m.air_util_tx == 0.75f);
    assert(mesh_device_metrics_encode(&measured, 0, encoded, 4) == 0);
    printf("  device telemetry ok\n");
}

static void test_extended_telemetry(void)
{
    /* meshtastic/telemetry.proto: device_metrics=2, uptime_seconds=5;
     * power_metrics=5, ch1_voltage=1 (V), ch1_current=2 (mA).
     * Independently written tags, varint 86400 and IEEE-754 3.75 / 300. */
    const uint8_t uptime[] = {0x12, 0x04, 0x28, 0x80, 0xa3, 0x05};
    const uint8_t power[] = {0x2a, 0x0a, 0x0d, 0, 0, 0x70, 0x40, 0x15, 0, 0, 0x96, 0x43};
    const uint8_t current[] = {0x2a, 0x05, 0x15, 0, 0, 0x96, 0x43};
    const uint8_t zero[] = {0x2a, 0x05, 0x15, 0, 0, 0, 0};
    uint8_t encoded[32];
    mesh_device_metrics_t d = {.has_uptime = true, .uptime_seconds = 86400};
    size_t n = mesh_device_metrics_encode(&d, 0, encoded, sizeof encoded);
    assert(n == sizeof uptime && !memcmp(encoded, uptime, n));
    assert(mesh_device_metrics_decode(uptime, sizeof uptime, &d));
    assert(d.has_uptime && d.uptime_seconds == 86400 && !d.has_battery && !d.has_voltage);
    mesh_power_metrics_t p = {.has_voltage = true, .voltage = 3.75f, .has_current = true, .current_ma = 300};
    n = mesh_power_metrics_encode(&p, 0, encoded, sizeof encoded);
    assert(n == sizeof power && !memcmp(encoded, power, n));
    assert(mesh_power_metrics_decode(power, sizeof power, &p));
    assert(p.has_voltage && p.voltage == 3.75f && p.has_current && p.current_ma == 300);
    p.has_voltage = false;
    n = mesh_power_metrics_encode(&p, 0, encoded, sizeof encoded);
    assert(n == sizeof current && !memcmp(encoded, current, n));
    assert(mesh_power_metrics_decode(current, sizeof current, &p) && !p.has_voltage);
    assert(mesh_power_metrics_decode(zero, sizeof zero, &p) && p.has_current && p.current_ma == 0);
    assert(!mesh_power_metrics_decode(power, sizeof power - 1, &p) && !p.has_voltage && !p.has_current);
    assert(!mesh_power_metrics_decode(uptime, sizeof uptime, &p));
    assert(!mesh_device_metrics_decode(power, sizeof power, &d));
    const uint8_t malformed[] = {0x2a, 0x02, 0x15, 0x00};
    assert(!mesh_power_metrics_decode(malformed, sizeof malformed, &p) && !p.has_current);
    memset(&p, 0, sizeof p);
    assert(!mesh_power_metrics_encode(&p, 0, encoded, sizeof encoded));
    p.has_current = true;
    assert(!mesh_power_metrics_encode(&p, 0, encoded, 6));
    puts("  uptime and power telemetry known-answer vectors ok");
}

static void test_environment_metrics(void)
{
    /* Vectors serialized by the official meshtastic Python package
     * (meshtastic.protobuf.telemetry_pb2), not by our codec. A BME280 station:
     * time, 21.5 C, 65 %, 1013.25 hPa, plus gas resistance and IAQ we skip. */
    const uint8_t bme[] = {
        0x0d,
        0x80,
        0x3b,
        0xb1,
        0x6a,
        0x1a,
        0x16,
        0x0d,
        0x00,
        0x00,
        0xac,
        0x41,
        0x15,
        0x00,
        0x00,
        0x82,
        0x42,
        0x1d,
        0x00,
        0x50,
        0x7d,
        0x44,
        0x25,
        0x00,
        0x00,
        0x40,
        0x41,
        0x38,
        0x2a,
    };
    mesh_environment_metrics_t e;
    assert(mesh_environment_metrics_decode(bme, sizeof bme, &e));
    assert(e.has_temperature && e.temperature == 21.5f);
    assert(e.has_relative_humidity && e.relative_humidity == 65.0f);
    assert(e.has_barometric_pressure && e.barometric_pressure == 1013.25f);
    assert(!mesh_environment_metrics_decode(bme, sizeof bme - 1, &e));
    assert(!e.has_temperature);
    /* It is not device telemetry, and device telemetry is not it. */
    mesh_device_metrics_t d;
    assert(!mesh_device_metrics_decode(bme, sizeof bme, &d));
    const uint8_t device[] = {
        0x0d,
        0,
        0,
        0,
        0,
        0x12,
        0x0c,
        0x08,
        0x64,
        0x15,
        0x66,
        0x66,
        0x86,
        0x40,
        0x1d,
        0x00,
        0x00,
        0x48,
        0x41,
    };
    assert(!mesh_environment_metrics_decode(device, sizeof device, &e));

    /* A BMP280: no humidity sensor, so no humidity -- absent, not 0 %. */
    const uint8_t bmp[] = {
        0x1a,
        0x0a,
        0x0d,
        0x00,
        0x00,
        0x50,
        0xc0,
        0x1d,
        0x00,
        0xa0,
        0x7a,
        0x44,
    };
    assert(mesh_environment_metrics_decode(bmp, sizeof bmp, &e));
    assert(e.has_temperature && e.temperature == -3.25f);
    assert(!e.has_relative_humidity);
    assert(e.has_barometric_pressure && e.barometric_pressure == 1002.5f);

    /* `optional` puts 0.0 on the wire: freezing is a reading. */
    const uint8_t zero[] = {0x1a, 0x05, 0x0d, 0x00, 0x00, 0x00, 0x00};
    assert(mesh_environment_metrics_decode(zero, sizeof zero, &e));
    assert(e.has_temperature && e.temperature == 0.0f);
    printf("  environment telemetry ok\n");
}

int main(void)
{
    printf("mesh payloads (User, Position)\n");
    test_user();
    test_user_unknown_fields_survive();
    test_user_without_id();
    test_user_role_presence();
    test_position();
    test_position_needs_both();
    test_garbage();
    test_device_metrics();
    test_extended_telemetry();
    test_environment_metrics();
    printf("mesh payloads: all passed\n");
    return 0;
}
