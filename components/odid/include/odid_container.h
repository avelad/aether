/*
 * odid_container — find the OpenDroneID payload inside a frame from the air.
 *
 * ASTM F3411 does not define a transport; it defines a message that four
 * different carriers wrap in four different envelopes. This unwraps them. What
 * comes out is raw ODID bytes — a single 25-byte message or a message pack —
 * which libopendroneid decodes.
 *
 * That split is the one worth keeping (it is how the reference implementation at
 * workspace/esp32-p4 is built): the radio side recognises only the CONTAINER and
 * forwards the bytes; the host decodes ONCE and feeds every consumer. On the
 * board the C6 does the recognising; on the simulator the bridge hands over an
 * advertisement and this runs here. Same function either way.
 *
 * EVERY BYTE HERE COMES FROM A STRANGER. A drone — or something pretending to be
 * one — controls both the lengths and the contents, so nothing is trusted: the
 * same discipline as ble_adv, and the tests feed it the same kind of hostile
 * input.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The Bluetooth SIG 16-bit UUID ASTM was assigned, and the application code that
 * marks the payload as Remote ID rather than anything else ASTM might send. */
#define ODID_BLE_SVC_UUID   0xFFFA
#define ODID_APP_CODE       0x0D

/* One ODID message is 25 bytes; a pack carries up to nine of them behind a
 * two-byte header, so 227 is the most that can legitimately arrive. */
#define ODID_MSG_SIZE       25
#define ODID_PACK_MAX       (2 + 9 * ODID_MSG_SIZE)

/* Which carrier the payload arrived on. Same order and meaning as the reference
 * implementation's rid_tech_t, so a capture from either side means the same. */
typedef enum {
    ODID_TECH_BLE_LEGACY  = 0,   /* BLE 4.x legacy advertising, 1M PHY   */
    ODID_TECH_BLE_LR      = 1,   /* BLE 5 extended advertising, Coded PHY */
    ODID_TECH_WIFI_BEACON = 2,   /* Wi-Fi Beacon, vendor-specific IE      */
    ODID_TECH_WIFI_NAN    = 3,   /* Wi-Fi NAN Service Discovery Frame     */
    ODID_TECH_COUNT
} odid_tech_t;

const char *odid_tech_name(odid_tech_t t);

/* Find the ODID payload in a BLE advertisement.
 *
 * `ad` is the raw AD structures — the same bytes ble_adv_parse() walks. Returns
 * a pointer INTO `ad` and writes the payload length to `out_len`, or NULL when
 * the advertisement carries no Remote ID.
 *
 * The message counter that sits between the app code and the payload is not
 * returned: it is a transport detail for detecting loss, and no field on screen
 * comes from it.
 */
const uint8_t *odid_from_ble_ad(const uint8_t *ad, size_t ad_len, size_t *out_len);

/* Find the ODID payload in the information elements of a Wi-Fi Beacon.
 *
 * Vendor-specific IE (0xDD) with OUI FA-0B-BC and vendor type 0x0D. Nothing on
 * this board can capture one yet — the C6 firmware does not exist and macOS
 * denies apps promiscuous Wi-Fi — but the shape is fixed by the standard and
 * testing it now costs nothing. */
const uint8_t *odid_from_wifi_ies(const uint8_t *ies, size_t ies_len, size_t *out_len);

/* True when `payload` is a message pack rather than a single message. Both are
 * valid input to libopendroneid, through different entry points. */
bool odid_is_pack(const uint8_t *payload, size_t len);

#ifdef __cplusplus
}
#endif
