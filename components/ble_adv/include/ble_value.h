/* ble_value — what a characteristic's bytes measure.
 *
 * The ones the Bluetooth SIG defines and a sensor sends by itself: heart rate,
 * temperature, humidity, pressure, battery, power, speed and cadence. Anything
 * else is bytes, and stays bytes. Pure, for the host tests. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BLE_VALUE_NONE = 0,
    BLE_VALUE_HEART,       /* beats a minute */
    BLE_VALUE_TEMPERATURE, /* degrees Celsius */
    BLE_VALUE_HUMIDITY,    /* % */
    BLE_VALUE_PRESSURE,    /* hPa */
    BLE_VALUE_BATTERY,     /* % */
    BLE_VALUE_POWER,       /* watts */
    BLE_VALUE_SPEED,       /* km/h */
    BLE_VALUE_CADENCE,     /* turns of the pedals a minute */
    BLE_VALUE_WHEEL,       /* turns of the wheel a minute */
} ble_value_kind_t;

/* What a speed and cadence sensor needs from one packet to the next: it sends
 * counters, not speeds. Zeroed before the first packet of a characteristic. */
typedef struct {
    bool seen, turning;
    uint32_t turns;
    uint16_t at;       /* of the last turn, in the sensor's clock: 1/1024 s */
    uint32_t moved_ms; /* when a packet last brought a new turn */
    double rate;
} ble_value_state_t;

/* What the characteristic measures, by its UUID ("2A37") and its packet: a cycling
 * sensor says in it whether it counts pedals or wheel. `d` may be NULL. */
ble_value_kind_t ble_value_kind(const char *uuid, const uint8_t *d, size_t n);

/* The value in one packet; false when it carries none: too short, not measured
 * yet, or marked unknown by the sensor. `now_ms` is any free-running clock. */
bool ble_value_decode(const char *uuid, const uint8_t *d, size_t n, ble_value_state_t *st,
    uint32_t now_ms, double *out);

#ifdef __cplusplus
}
#endif
