/* Formats: the Bluetooth SIG's GATT Specification Supplement. Everything is
 * least significant byte first. */
#include "ble_value.h"

#include <math.h>
#include <string.h>

/* A pedal at 20 turns a minute brings a new turn every 3 s. Without one for
 * longer than this it has stopped. */
#define STOPPED_MS 3500

static uint16_t u16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t u32(const uint8_t *p)
{
    return (uint32_t)u16(p) | ((uint32_t)u16(p + 2) << 16);
}

ble_value_kind_t ble_value_kind(const char *uuid, const uint8_t *d, size_t n)
{
    static const struct {
        char uuid[5];
        ble_value_kind_t kind;
    } K[] = {
        {"2A19", BLE_VALUE_BATTERY},
        {"2A1C", BLE_VALUE_TEMPERATURE}, /* Temperature Measurement */
        {"2A1E", BLE_VALUE_TEMPERATURE}, /* Intermediate Temperature */
        {"2A37", BLE_VALUE_HEART},
        {"2A53", BLE_VALUE_SPEED},   /* RSC Measurement: running */
        {"2A5B", BLE_VALUE_CADENCE}, /* CSC Measurement: cycling */
        {"2A63", BLE_VALUE_POWER},
        {"2A6D", BLE_VALUE_PRESSURE},
        {"2A6E", BLE_VALUE_TEMPERATURE},
        {"2A6F", BLE_VALUE_HUMIDITY},
        {"2AD2", BLE_VALUE_SPEED}, /* Indoor Bike Data */
    };
    for (size_t i = 0; i < sizeof K / sizeof K[0]; i++) {
        if (strcmp(uuid, K[i].uuid) == 0) {
            const bool wheel_only = K[i].kind == BLE_VALUE_CADENCE && d && n && (d[0] & 0x03) == 0x01;
            return wheel_only ? BLE_VALUE_WHEEL : K[i].kind;
        }
    }
    return BLE_VALUE_NONE;
}

/* IEEE 11073 32-bit FLOAT: a signed 24-bit mantissa and a signed power of ten.
 * The five mantissas around the ends of the range are NaN, the infinities, "not
 * at this resolution" and one reserved. */
static bool medical_float(const uint8_t *p, double *out)
{
    const uint32_t raw = u32(p);
    int32_t m = (int32_t)(raw & 0xFFFFFF);
    if (m >= 0x7FFFFE && m <= 0x800002) {
        return false;
    }
    if (m & 0x800000) {
        m -= 0x1000000;
    }
    *out = m * pow(10.0, (int8_t)(raw >> 24));
    return true;
}

static bool heart(const uint8_t *d, size_t n, double *out)
{
    const bool wide = n >= 1 && (d[0] & 0x01);
    if (n < (wide ? 3U : 2U)) {
        return false;
    }
    *out = wide ? u16(d + 1) : d[1];
    return true;
}

static bool thermometer(const uint8_t *d, size_t n, double *out)
{
    if (n < 5 || !medical_float(d + 1, out)) {
        return false;
    }
    if (d[0] & 0x01) {
        *out = (*out - 32.0) * 5.0 / 9.0;
    }
    return true;
}

/* Turns a minute from a counter and the time of its last turn. Both wrap. A
 * packet with no new turn holds the rate until the sensor has been still for
 * long enough to say it stopped. */
static bool turning(ble_value_state_t *st, uint32_t turns, uint32_t mask, uint16_t at, uint32_t now_ms,
    double *out)
{
    const uint32_t more = (turns - st->turns) & mask;
    const uint16_t ticks = (uint16_t)(at - st->at);
    const bool first = !st->seen;
    if (first) {
        st->moved_ms = now_ms;
    } else if (more && ticks) {
        st->rate = more * 60.0 * 1024.0 / ticks;
        st->turning = true;
        st->moved_ms = now_ms;
    } else if ((uint32_t)(now_ms - st->moved_ms) > STOPPED_MS) {
        st->rate = 0;
        st->turning = true;
    }
    st->seen = true;
    st->turns = turns;
    st->at = at;
    *out = st->rate;
    return st->turning;
}

static bool cycling(const uint8_t *d, size_t n, ble_value_state_t *st, uint32_t now_ms, double *out)
{
    if (n < 1) {
        return false;
    }
    const bool wheel = d[0] & 0x01;
    const size_t crank_at = wheel ? 7 : 1;
    if (d[0] & 0x02) {
        return n >= crank_at + 4 &&
               turning(st, u16(d + crank_at), 0xFFFF, u16(d + crank_at + 2), now_ms, out);
    }
    return wheel && n >= 7 && turning(st, u32(d + 1), 0xFFFFFFFF, u16(d + 5), now_ms, out);
}

bool ble_value_decode(const char *uuid, const uint8_t *d, size_t n, ble_value_state_t *st,
    uint32_t now_ms, double *out)
{
    if (strcmp(uuid, "2A37") == 0) {
        return heart(d, n, out);
    }
    if (strcmp(uuid, "2A1C") == 0 || strcmp(uuid, "2A1E") == 0) {
        return thermometer(d, n, out);
    }
    if (strcmp(uuid, "2A5B") == 0) {
        return cycling(d, n, st, now_ms, out);
    }
    if (strcmp(uuid, "2A19") == 0 && n >= 1 && d[0] <= 100) {
        *out = d[0];
        return true;
    }
    if (strcmp(uuid, "2A6E") == 0 && n >= 2 && u16(d) != 0x8000) {
        *out = (int16_t)u16(d) / 100.0;
        return true;
    }
    if (strcmp(uuid, "2A6F") == 0 && n >= 2 && u16(d) != 0xFFFF) {
        *out = u16(d) / 100.0;
        return true;
    }
    if (strcmp(uuid, "2A6D") == 0 && n >= 4) {
        *out = u32(d) / 1000.0; /* tenths of a pascal */
        return true;
    }
    if (strcmp(uuid, "2A63") == 0 && n >= 4) {
        *out = (int16_t)u16(d + 2);
        return true;
    }
    if (strcmp(uuid, "2A53") == 0 && n >= 3) {
        *out = u16(d + 1) / 256.0 * 3.6;
        return true;
    }
    /* Bit 0 set means "more data follows", and the speed is not in this one. */
    if (strcmp(uuid, "2AD2") == 0 && n >= 4 && !(d[0] & 0x01)) {
        *out = u16(d + 2) / 100.0;
        return true;
    }
    return false;
}
