/* The expected values are worked out by hand from the formats the Bluetooth SIG
 * publishes (GATT Specification Supplement) and, for the medical float, from the
 * examples of IEEE 11073-20601: 36.4 degrees is mantissa 364, exponent -1. */
#include <math.h>
#include <stdio.h>

#include "ble_value.h"

static int fails;

static void want(const char *what, const char *uuid, const uint8_t *d, size_t n, bool ok, double v)
{
    ble_value_state_t st = {0};
    double got = -999;
    const bool r = ble_value_decode(uuid, d, n, &st, 0, &got);
    if (r != ok || (ok && fabs(got - v) > 0.006)) {
        printf("  FAIL: %s -> %d %.3f, want %d %.3f\n", what, r, got, ok, v);
        fails++;
    }
}
#define B(...) (const uint8_t[]){__VA_ARGS__}, sizeof((const uint8_t[]){__VA_ARGS__})

static void turn(const char *what, ble_value_state_t *st, const uint8_t *d, size_t n, uint32_t ms, bool ok,
    double v)
{
    double got = -999;
    const bool r = ble_value_decode("2A5B", d, n, st, ms, &got);
    if (r != ok || (ok && fabs(got - v) > 0.006)) {
        printf("  FAIL: %s -> %d %.3f, want %d %.3f\n", what, r, got, ok, v);
        fails++;
    }
}

int main(void)
{
    want("heart, one byte", "2A37", B(0x00, 72), true, 72);
    want("heart, two bytes", "2A37", B(0x01, 0x2C, 0x01), true, 300);
    want("heart, with R-R intervals", "2A37", B(0x16, 64, 0xB4, 0x03), true, 64);
    want("heart, cut", "2A37", B(0x01, 72), false, 0);
    want("thermometer, Celsius", "2A1C", B(0x00, 0x6C, 0x01, 0x00, 0xFF), true, 36.4);
    want("thermometer, 98.6 F", "2A1C", B(0x01, 0xDA, 0x03, 0x00, 0xFF), true, 37.0);
    want("thermometer, -5.5", "2A1E", B(0x00, 0xC9, 0xFF, 0xFF, 0xFF), true, -5.5);
    want("thermometer, not a number", "2A1C", B(0x00, 0xFF, 0xFF, 0x7F, 0x00), false, 0);
    want("temperature 21.37", "2A6E", B(0x59, 0x08), true, 21.37);
    want("temperature -2.50", "2A6E", B(0x06, 0xFF), true, -2.5);
    want("temperature unknown", "2A6E", B(0x00, 0x80), false, 0);
    want("humidity 45.60", "2A6F", B(0xD0, 0x11), true, 45.6);
    want("humidity unknown", "2A6F", B(0xFF, 0xFF), false, 0);
    want("pressure 1013.25 hPa", "2A6D", B(0x02, 0x76, 0x0F, 0x00), true, 1013.25);
    want("battery", "2A19", B(87), true, 87);
    want("battery over 100", "2A19", B(0xFF), false, 0);
    want("power 250 W", "2A63", B(0x00, 0x00, 0xFA, 0x00), true, 250);
    want("power -3 W", "2A63", B(0x00, 0x00, 0xFD, 0xFF), true, -3);
    want("running 2.5 m/s", "2A53", B(0x00, 0x80, 0x02, 0xB4), true, 9);
    want("indoor bike 31.50 km/h", "2AD2", B(0x00, 0x00, 0x4E, 0x0C), true, 31.5);
    want("indoor bike, second part", "2AD2", B(0x01, 0x00, 0x4E, 0x0C), false, 0);
    want("empty", "2A37", NULL, 0, false, 0);
    want("unknown", "FFF1", B(1, 2, 3, 4), false, 0);

    /* 90 turns a minute is one every 682.67 ticks: 3 turns in 2048. */
    ble_value_state_t st = {0};
    turn("first packet", &st, B(0x02, 0xFE, 0xFF, 0x00, 0xFC), 0, false, 0);
    turn("both counters wrap", &st, B(0x02, 0x01, 0x00, 0x00, 0x04), 2000, true, 90);
    turn("no new turn holds", &st, B(0x02, 0x01, 0x00, 0x00, 0x04), 3000, true, 90);
    turn("still for 4 s", &st, B(0x02, 0x01, 0x00, 0x00, 0x04), 6000, true, 0);
    /* Wheel and crank in one packet: the crank is after the wheel's six bytes. */
    st = (ble_value_state_t){0};
    turn("both, first", &st, B(0x03, 1, 0, 0, 0, 0, 0, 10, 0, 0, 0), 0, false, 0);
    turn("both, 60", &st, B(0x03, 9, 0, 0, 0, 0, 4, 11, 0, 0, 4), 1000, true, 60);
    /* Wheel only: 5 turns in a second. */
    st = (ble_value_state_t){0};
    turn("wheel, first", &st, B(0x01, 0xFF, 0xFF, 0, 0, 0, 0), 0, false, 0);
    turn("wheel, 300", &st, B(0x01, 0x04, 0, 1, 0, 0, 4), 1000, true, 300);
    if (ble_value_kind("2A5B", B(0x01)) != BLE_VALUE_WHEEL || ble_value_kind("2A5B", B(0x03)) != BLE_VALUE_CADENCE ||
        ble_value_kind("2A37", NULL, 0) != BLE_VALUE_HEART || ble_value_kind("2A29", NULL, 0) != BLE_VALUE_NONE) {
        puts("  FAIL: kinds");
        fails++;
    }
    puts(fails ? "ble_value: FAILED" : "ble_value: all pass");
    return fails != 0;
}
