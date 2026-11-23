#include "mesh_telemetry.h"
#include <math.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#else
#define EXT_RAM_BSS_ATTR
#endif
static const mesh_telemetry_field_t FIELDS[] = {
    {2, 1, 0, false, "battery_level", ""},
    {2, 2, 5, false, "voltage", "V"},
    {2, 3, 5, false, "channel_utilization", "%"},
    {2, 4, 5, false, "air_util_tx", "%"},
    {2, 5, 0, false, "uptime_seconds", "s"},
    {3, 1, 5, false, "temperature", "°C"},
    {3, 2, 5, false, "relative_humidity", "%"},
    {3, 3, 5, false, "barometric_pressure", "hPa"},
    {3, 4, 5, false, "gas_resistance", "MΩ"},
    {3, 5, 5, false, "voltage", "V"},
    {3, 6, 5, false, "current", "mA"},
    {3, 7, 0, false, "iaq", ""},
    {3, 8, 5, false, "distance", "mm"},
    {3, 9, 5, false, "lux", "lx"},
    {3, 10, 5, false, "white_lux", "lx"},
    {3, 11, 5, false, "ir_lux", "lx"},
    {3, 12, 5, false, "uv_lux", "lx"},
    {3, 13, 0, false, "wind_direction", "°"},
    {3, 14, 5, false, "wind_speed", "m/s"},
    {3, 15, 5, false, "weight", "kg"},
    {3, 16, 5, false, "wind_gust", "m/s"},
    {3, 17, 5, false, "wind_lull", "m/s"},
    {3, 18, 5, false, "radiation", "µR/h"},
    {3, 19, 5, false, "rainfall_1h", "mm"},
    {3, 20, 5, false, "rainfall_24h", "mm"},
    {3, 21, 0, false, "soil_moisture", "%"},
    {3, 22, 5, false, "soil_temperature", "°C"},
    {3, 24, 5, false, "adc_voltage_ch0", "V"},
    {3, 25, 5, false, "adc_voltage_ch1", "V"},
    {3, 26, 5, false, "adc_voltage_ch2", "V"},
    {3, 27, 5, false, "adc_voltage_ch3", "V"},
    {3, 28, 5, false, "adc_voltage_ch4", "V"},
    {3, 29, 5, false, "adc_voltage_ch5", "V"},
    {3, 30, 5, false, "adc_voltage_ch6", "V"},
    {3, 31, 5, false, "adc_voltage_ch7", "V"},
    {3, 32, 5, false, "one_wire_temperature_ch0", "°C"},
    {3, 33, 5, false, "one_wire_temperature_ch1", "°C"},
    {3, 34, 5, false, "one_wire_temperature_ch2", "°C"},
    {3, 35, 5, false, "one_wire_temperature_ch3", "°C"},
    {3, 36, 5, false, "one_wire_temperature_ch4", "°C"},
    {3, 37, 5, false, "one_wire_temperature_ch5", "°C"},
    {3, 38, 5, false, "one_wire_temperature_ch6", "°C"},
    {3, 39, 5, false, "one_wire_temperature_ch7", "°C"},
    {3, 40, 0, false, "lightning_strike_count_1h", ""},
    {3, 41, 5, false, "lightning_distance_km", "km"},
    {4, 1, 0, false, "pm10_standard", "µg/m³"},
    {4, 2, 0, false, "pm25_standard", "µg/m³"},
    {4, 3, 0, false, "pm100_standard", "µg/m³"},
    {4, 4, 0, false, "pm10_environmental", "µg/m³"},
    {4, 5, 0, false, "pm25_environmental", "µg/m³"},
    {4, 6, 0, false, "pm100_environmental", "µg/m³"},
    {4, 7, 0, false, "particles_03um", "/0.1 l"},
    {4, 8, 0, false, "particles_05um", "/0.1 l"},
    {4, 9, 0, false, "particles_10um", "/0.1 l"},
    {4, 10, 0, false, "particles_25um", "/0.1 l"},
    {4, 11, 0, false, "particles_50um", "/0.1 l"},
    {4, 12, 0, false, "particles_100um", "/0.1 l"},
    {4, 13, 0, false, "co2", "ppm"},
    {4, 14, 5, false, "co2_temperature", "°C"},
    {4, 15, 5, false, "co2_humidity", "%"},
    {4, 16, 5, false, "form_formaldehyde", "ppb"},
    {4, 17, 5, false, "form_humidity", "%"},
    {4, 18, 5, false, "form_temperature", "°C"},
    {4, 19, 0, false, "pm40_standard", "µg/m³"},
    {4, 20, 0, false, "particles_40um", "/0.1 l"},
    {4, 21, 5, false, "pm_temperature", "°C"},
    {4, 22, 5, false, "pm_humidity", "%"},
    {4, 23, 5, false, "pm_voc_idx", ""},
    {4, 24, 5, false, "pm_nox_idx", ""},
    {4, 25, 5, false, "particles_tps", "µm"},
    {4, 26, 0, false, "pm_status_flags", ""},
    {5, 1, 5, false, "ch1_voltage", "V"},
    {5, 2, 5, false, "ch1_current", "mA"},
    {5, 3, 5, false, "ch2_voltage", "V"},
    {5, 4, 5, false, "ch2_current", "mA"},
    {5, 5, 5, false, "ch3_voltage", "V"},
    {5, 6, 5, false, "ch3_current", "mA"},
    {5, 7, 5, false, "ch4_voltage", "V"},
    {5, 8, 5, false, "ch4_current", "mA"},
    {5, 9, 5, false, "ch5_voltage", "V"},
    {5, 10, 5, false, "ch5_current", "mA"},
    {5, 11, 5, false, "ch6_voltage", "V"},
    {5, 12, 5, false, "ch6_current", "mA"},
    {5, 13, 5, false, "ch7_voltage", "V"},
    {5, 14, 5, false, "ch7_current", "mA"},
    {5, 15, 5, false, "ch8_voltage", "V"},
    {5, 16, 5, false, "ch8_current", "mA"},
    {6, 1, 0, false, "uptime_seconds", "s"},
    {6, 2, 5, false, "channel_utilization", "%"},
    {6, 3, 5, false, "air_util_tx", "%"},
    {6, 4, 0, false, "num_packets_tx", ""},
    {6, 5, 0, false, "num_packets_rx", ""},
    {6, 6, 0, false, "num_packets_rx_bad", ""},
    {6, 7, 0, false, "num_online_nodes", ""},
    {6, 8, 0, false, "num_total_nodes", ""},
    {6, 9, 0, false, "num_rx_dupe", ""},
    {6, 10, 0, false, "num_tx_relay", ""},
    {6, 11, 0, false, "num_tx_relay_canceled", ""},
    {6, 12, 0, false, "heap_total_bytes", "B"},
    {6, 13, 0, false, "heap_free_bytes", "B"},
    {6, 14, 0, false, "num_tx_dropped", ""},
    {6, 15, 0, true, "noise_floor", "dBm"},
    {7, 1, 0, false, "heart_bpm", "bpm"},
    {7, 2, 0, false, "spO2", "%"},
    {7, 3, 5, false, "temperature", "°C"},
    {8, 1, 0, false, "uptime_seconds", "s"},
    {8, 2, 0, false, "freemem_bytes", "B"},
    {8, 3, 0, false, "diskfree1_bytes", "B"},
    {8, 4, 0, false, "diskfree2_bytes", "B"},
    {8, 5, 0, false, "diskfree3_bytes", "B"},
    {8, 6, 0, false, "load1", ""},
    {8, 7, 0, false, "load5", ""},
    {8, 8, 0, false, "load15", ""},
    {8, 9, 2, false, "user_string", ""},
    {9, 1, 0, false, "packets_inspected", ""},
    {9, 2, 0, false, "position_dedup_drops", ""},
    {9, 3, 0, false, "nodeinfo_cache_hits", ""},
    {9, 4, 0, false, "rate_limit_drops", ""},
    {9, 5, 0, false, "unknown_packet_drops", ""},
    {9, 6, 0, false, "hop_exhausted_packets", ""},
    {9, 7, 0, false, "router_hops_preserved", ""},
    {11, 1, 5, false, "soil_ph", ""},
    {11, 2, 5, false, "ph", ""},
    {11, 3, 5, false, "electrical_conductivity", "mS/cm"},
    {11, 4, 5, false, "salinity", "mg/l"},
    {11, 5, 5, false, "nitrogen", "mg/kg"},
    {11, 6, 5, false, "phosphorus", "mg/kg"},
    {11, 7, 5, false, "potassium", "mg/kg"},
    {11, 8, 5, false, "dissolved_oxygen", "mg/l"},
    {11, 9, 5, false, "orp", "mV"},
    {11, 10, 5, false, "chemical_oxygen_demand", "mg/l"},
    {11, 11, 5, false, "turbidity", "NTU"},
    {11, 12, 5, false, "nitrate", "ppm"},
    {11, 13, 5, false, "ammonium", "ppm"},
    {11, 14, 5, false, "biochemical_oxygen_demand", "mg/l"},
    {11, 15, 5, false, "solar_irradiance", "W/m²"},
};
const mesh_telemetry_field_t *mesh_telemetry_field(uint8_t variant, uint8_t field)
{
    for (size_t i = 0; i < sizeof FIELDS / sizeof FIELDS[0]; i++) {
        if (FIELDS[i].variant == variant && FIELDS[i].field == field) {
            return &FIELDS[i];
        }
    }
    return NULL;
}

/* The one variant the envelope carries, and its payload. */
static bool telemetry_variant(
    const uint8_t *buf, size_t len, mesh_telemetry_report_t *out, const uint8_t **payload, size_t *size)
{
    mesh_pb_reader_t outer;
    mesh_pb_reader_init(&outer, buf, len);
    uint32_t f;
    uint8_t wire;
    while (mesh_pb_tag(&outer, &f, &wire)) {
        if (f <= UINT8_MAX && mesh_telemetry_field((uint8_t)f, 1)) {
            /* Multiple variants are ambiguous: never file one as another. */
            if (out->variant || wire != MESH_PB_BYTES || !mesh_pb_bytes(&outer, payload, size)) {
                return false;
            }
            out->variant = (uint8_t)f;
        } else if (!mesh_pb_skip(&outer, wire)) {
            return false;
        }
    }
    return mesh_pb_ok(&outer) && out->variant;
}
/* Text, cut on a UTF-8 boundary, with control characters as spaces. */
static void telemetry_text(mesh_telemetry_report_t *out, const uint8_t *text, size_t n)
{
    if (n >= sizeof out->text) {
        n = sizeof out->text - 1;
        while (n && (text[n] & 0xc0u) == 0x80u) {
            n--;
        }
    }
    for (size_t k = 0; k < n; k++) {
        out->text[k] = text[k] < 32 || text[k] == 127 ? ' ' : (char)text[k];
    }
    out->text[n] = 0;
}
/* A sensor reading outside what the sensor can measure is not kept. */
static bool telemetry_plausible(uint8_t variant, uint32_t f, float real)
{
    if (variant != 3) {
        return true;
    }
    return !((f == 1 && (real < -90 || real > 70)) || (f == 2 && (real < 0 || real > 100)) ||
             (f == 3 && (real < 300 || real > 1100)));
}
/* A numeric field. -1: the message does not parse, 0: drop it, 1: keep it. */
static int telemetry_number(mesh_pb_reader_t *inner, const mesh_telemetry_field_t *desc, uint32_t f,
    uint8_t variant, mesh_telemetry_value_t *value)
{
    if (desc->wire == MESH_PB_I32) {
        uint32_t bits;
        if (!mesh_pb_fixed32(inner, &bits)) {
            return -1;
        }
        memcpy(&value->real, &bits, sizeof bits);
        if (!isfinite(value->real)) {
            return 0;
        }
    } else {
        if (!mesh_pb_varint(inner, &value->integer)) {
            return -1;
        }
        if (!desc->signed_value && !(variant == 8 && f >= 2 && f <= 5) && value->integer > UINT32_MAX) {
            return -1;
        }
    }
    return telemetry_plausible(variant, f, value->real) ? 1 : 0;
}
/* The last value of a repeated field wins its slot. */
static bool telemetry_store(mesh_telemetry_report_t *out, const mesh_telemetry_value_t *value)
{
    unsigned slot = out->count;
    for (unsigned i = 0; i < out->count; i++) {
        if (out->values[i].field == value->field) {
            slot = i;
        }
    }
    if (slot >= MESH_TELEMETRY_FIELDS) {
        return false;
    }
    if (slot == out->count) {
        out->count++;
    }
    out->values[slot] = *value;
    return true;
}
/* One field of the variant. False means the message does not parse. */
static bool telemetry_field(
    mesh_pb_reader_t *inner, uint32_t f, uint8_t wire, mesh_telemetry_report_t *out, uint64_t *present)
{
    const mesh_telemetry_field_t *desc =
        f <= UINT8_MAX ? mesh_telemetry_field(out->variant, (uint8_t)f) : NULL;
    if (!desc) {
        return mesh_pb_skip(inner, wire);
    }
    if (wire != desc->wire) {
        return false;
    }
    *present |= UINT64_C(1) << f;
    out->has_fields = true;
    if (wire == MESH_PB_BYTES) {
        const uint8_t *text;
        size_t n;
        if (!mesh_pb_bytes(inner, &text, &n)) {
            return false;
        }
        telemetry_text(out, text, n);
        return true;
    }
    mesh_telemetry_value_t value = {.field = (uint8_t)f};
    int kept = telemetry_number(inner, desc, f, out->variant, &value);
    return kept >= 0 && (!kept || telemetry_store(out, &value));
}
/* Proto3 non-optional statistics/host scalars default to zero. Optional
 * sensor fields remain absent; malformed/nonfinite present fields do not
 * silently become zero. Empty request selectors are filtered by service. */
static void telemetry_defaults(mesh_telemetry_report_t *out, uint64_t present)
{
    unsigned maximum = 0;
    if (out->variant == 6) {
        maximum = 15;
    } else if (out->variant == 9) {
        maximum = 7;
    } else if (out->variant == 8) {
        maximum = 8;
    }
    for (unsigned field = 1; field <= maximum; field++) {
        if ((present & (UINT64_C(1) << field)) || (out->variant == 8 && (field == 4 || field == 5))) {
            continue;
        }
        out->values[out->count++] = (mesh_telemetry_value_t){.field = (uint8_t)field};
    }
}
bool mesh_telemetry_decode(const uint8_t *buf, size_t len, mesh_telemetry_report_t *out)
{
    if (!out || (!buf && len) || len > MESH_MAX_PAYLOAD_LEN) {
        return false;
    }
    memset(out, 0, sizeof *out);
    const uint8_t *payload = NULL;
    size_t size = 0;
    if (!telemetry_variant(buf, len, out, &payload, &size)) {
        return false;
    }
    mesh_pb_reader_t inner;
    mesh_pb_reader_init(&inner, payload, size);
    uint64_t present = 0;
    uint32_t f;
    uint8_t wire;
    while (mesh_pb_tag(&inner, &f, &wire)) {
        if (!telemetry_field(&inner, f, wire, out, &present)) {
            return false;
        }
    }
    if (!mesh_pb_ok(&inner)) {
        return false;
    }
    telemetry_defaults(out, present);
    return true;
}

EXT_RAM_BSS_ATTR static mesh_telemetry_report_t REPORTS[MESH_TELEMETRY_REPORTS];
static uint32_t revision;
void mesh_telemetry_clear(void)
{
    memset(REPORTS, 0, sizeof REPORTS);
    revision++;
}
uint32_t mesh_telemetry_revision(void)
{
    return revision;
}
bool mesh_telemetry_store(uint32_t node, uint32_t now_s, const mesh_telemetry_report_t *report)
{
    if (!node || node == MESH_NODE_BROADCAST || !report || report->count > MESH_TELEMETRY_FIELDS ||
        !mesh_telemetry_field(report->variant, 1) || (!report->count && !report->text[0])) {
        return false;
    }
    unsigned slot = 0;
    for (unsigned i = 0; i < MESH_TELEMETRY_REPORTS; i++) {
        if (REPORTS[i].node == node && REPORTS[i].variant == report->variant) {
            slot = i;
            goto store;
        }
        if (!REPORTS[i].node) {
            slot = i;
            goto store;
        }
        if (REPORTS[i].revision < REPORTS[slot].revision) {
            slot = i;
        }
    }
store:
    REPORTS[slot] = *report;
    REPORTS[slot].node = node;
    REPORTS[slot].heard_s = now_s;
    REPORTS[slot].revision = ++revision;
    return true;
}
bool mesh_telemetry_snapshot(uint32_t node, uint8_t variant, mesh_telemetry_report_t *out)
{
    if (!out) {
        return false;
    }
    for (unsigned i = 0; i < MESH_TELEMETRY_REPORTS; i++) {
        if (REPORTS[i].node == node && REPORTS[i].variant == variant) {
            *out = REPORTS[i];
            return true;
        }
    }
    memset(out, 0, sizeof *out);
    return false;
}
