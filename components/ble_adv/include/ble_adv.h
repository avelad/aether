/*
 * ble_adv — decode a BLE advertisement, and say what the thing probably is.
 *
 * Pure C: no LVGL, no ESP-IDF, no radio. Host-tested, because this is the one
 * component in the project that parses bytes arriving from strangers. Every
 * length in an advertisement is attacker-controlled — a device can claim an AD
 * structure is 200 bytes long inside a 31-byte payload, and a parser that
 * believes it reads off the end of the buffer. Nothing here trusts a length it
 * has not checked against the remaining bytes.
 *
 * WHAT THIS CAN AND CANNOT SEE (PHASE5-ANALYSIS §11.8)
 *
 * Everything below comes from the advertisement alone — no connection, no
 * transmission, and therefore no way for the observed device to know we exist.
 * That also bounds it: an advertisement is at most 31 bytes (251 with BLE 5
 * extended), so it carries identity and whatever telemetry the vendor CHOSE to
 * broadcast. It never carries GATT characteristic values.
 *
 * In particular a service UUID appearing in the advertisement means only "I have
 * this service". Seeing 0x180A here does not yield a manufacturer string; that
 * lives behind a connection. And the list is frequently marked INCOMPLETE
 * (BLE_AD_INCOMP_UUIDS16) because 31 bytes does not fit, so absence proves
 * nothing either.
 *
 * IDENTIFICATION IS HEURISTIC. Apple Continuity, Microsoft Swift Pair, Google
 * Fast Pair and the vendor beacon formats are reverse-engineered, not published.
 * They work, they are what every BLE analyser does, and they will occasionally
 * be wrong or go stale when a vendor changes a byte.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* An advertisement payload cannot exceed this. BLE 5 extended advertising
 * raises it to 251 per PDU; both numbers are from the spec via NimBLE's
 * BLE_HCI_MAX_ADV_DATA_LEN / BLE_HCI_MAX_EXT_ADV_DATA_LEN. */
#define BLE_ADV_LEGACY_MAX  31
#define BLE_ADV_EXT_MAX     251

/* AD structure types, from the Core Specification Supplement. Only the ones this
 * parser acts on; unknown types are skipped, not rejected. */
#define BLE_AD_FLAGS            0x01
#define BLE_AD_INCOMP_UUIDS16   0x02
#define BLE_AD_COMP_UUIDS16     0x03
#define BLE_AD_INCOMP_UUIDS128  0x06
#define BLE_AD_COMP_UUIDS128    0x07
#define BLE_AD_SHORT_NAME       0x08
#define BLE_AD_COMP_NAME        0x09
#define BLE_AD_TX_POWER         0x0A
#define BLE_AD_SVC_DATA_16      0x16
#define BLE_AD_APPEARANCE       0x19
#define BLE_AD_MFG_DATA         0xFF

/* Bluetooth SIG company identifiers we decode by name. The full table is ~3,600
 * entries and lives in a file (PHASE5-ANALYSIS §10.4); these few are here
 * because the parser branches on them. */
#define BLE_CO_APPLE       0x004C
#define BLE_CO_MICROSOFT   0x0006
#define BLE_CO_GOOGLE      0x00E0
#define BLE_CO_SAMSUNG     0x0075
#define BLE_CO_TUYA        0x07D0

/* 16-bit service UUIDs that identify a format rather than a capability. */
#define BLE_SVC_EDDYSTONE  0xFEAA
#define BLE_SVC_FAST_PAIR  0xFE2C
#define BLE_SVC_TILE       0xFEED
#define BLE_SVC_XIAOMI     0xFE95
#define BLE_SVC_FINDMY     0xFD44   /* Apple's Find My accessory service */

/* What we think it is. Ordered so that a more specific guess wins; see
 * ble_adv_classify(). */
typedef enum {
    BLE_KIND_UNKNOWN = 0,
    BLE_KIND_IBEACON,
    BLE_KIND_EDDYSTONE_UID,
    BLE_KIND_EDDYSTONE_URL,
    BLE_KIND_EDDYSTONE_TLM,
    BLE_KIND_EDDYSTONE_EID,
    BLE_KIND_APPLE_CONTINUITY,   /* AirPods, Watch, HomePod, handoff, … */
    BLE_KIND_APPLE_FINDMY,       /* AirTag and Find My accessories */
    BLE_KIND_MS_SWIFT_PAIR,
    BLE_KIND_GOOGLE_FAST_PAIR,
    BLE_KIND_TILE,
    BLE_KIND_XIAOMI,
    BLE_KIND_TUYA,
    BLE_KIND_COUNT,
} ble_kind_t;

/* Apple Continuity message types, the ones worth naming on screen. Apple packs
 * several of these into one manufacturer-data blob; we report the first. */
#define BLE_APPLE_PROXIMITY_PAIR  0x07   /* AirPods and friends announcing */
#define BLE_APPLE_AIRPRINT        0x03
#define BLE_APPLE_AIRDROP         0x05
#define BLE_APPLE_HANDOFF         0x0C
#define BLE_APPLE_NEARBY_ACTION   0x0F
#define BLE_APPLE_NEARBY_INFO     0x10
#define BLE_APPLE_FINDMY          0x12

/* Eddystone frame types, the first byte of its service data. */
#define BLE_EDDY_UID  0x00
#define BLE_EDDY_URL  0x10
#define BLE_EDDY_TLM  0x20
#define BLE_EDDY_EID  0x30

#define BLE_ADV_NAME_MAX  32
#define BLE_ADV_RAW_MAX   62
#define BLE_ADV_URL_MAX   64
#define BLE_ADV_UUID16_MAX 8

/* Everything a single advertisement yielded. Zero-initialise before parsing;
 * `has_*` flags say which fields were actually present, because "absent" and
 * "present and zero" are genuinely different — a beacon really can report 0 %
 * battery. */
typedef struct {
    const uint8_t *raw_ad;              /* valid only while the caller's buffer lives */
    uint8_t raw_ad_len;                 /* bounded preview for the selected sheet */
    /* --- raw AD structures --- */
    bool     has_flags;
    uint8_t  flags;

    bool     has_name;
    bool     name_complete;             /* false when only a shortened name came */
    char     name[BLE_ADV_NAME_MAX];

    bool     has_tx_power;
    int8_t   tx_power;                  /* dBm as advertised, NOT power at 1 m */

    bool     has_appearance;
    uint16_t appearance;

    uint16_t uuid16[BLE_ADV_UUID16_MAX];
    uint8_t  uuid16_count;
    bool     uuid16_complete;           /* false if the list said "incomplete" */

    bool     has_svc_data;
    uint16_t svc_uuid;
    const uint8_t *svc_data;            /* points INTO the caller's buffer */
    uint8_t  svc_data_len;

    bool     has_mfg;
    uint16_t company;
    const uint8_t *mfg_data;            /* payload after the company id */
    uint8_t  mfg_data_len;

    /* --- classification --- */
    ble_kind_t kind;

    /* iBeacon (kind == BLE_KIND_IBEACON) */
    uint8_t  ibeacon_uuid[16];
    uint16_t ibeacon_major;
    uint16_t ibeacon_minor;
    int8_t   ibeacon_tx_1m;             /* measured power at 1 m — feed to
                                         * scan_distance_m() instead of guessing */

    /* Eddystone-UID / -URL / -TLM */
    int8_t   eddy_tx_0m;
    char     eddy_url[BLE_ADV_URL_MAX];
    uint16_t eddy_batt_mv;
    float    eddy_temp_c;
    bool     has_eddy_temp;
    uint32_t eddy_uptime_s;

    /* Apple Continuity */
    uint8_t  apple_type;                /* BLE_APPLE_* */

    /* Set when a length field pointed past the end of the buffer. The fields
     * parsed before that point are still valid — a truncated advertisement is
     * normal on the air, not an attack — but a caller showing "raw payload"
     * should say it was cut short. */
    bool     truncated;
} ble_adv_t;

/* Parse `len` bytes of advertisement data into `out`.
 *
 * Returns true if at least one AD structure was understood. `out` is fully
 * zeroed first, so a false return still leaves a safe, empty struct.
 *
 * IMPORTANT: `out->svc_data` and `out->mfg_data` point into `data`. They are
 * valid only as long as the caller's buffer is. Copy what you intend to keep. */
bool ble_adv_parse(const uint8_t *data, size_t len, ble_adv_t *out);

/* A short human label for a classification, in English, for logs and for the
 * i18n-free case. Never NULL. Screen text goes through the app's own T() —
 * this component has no business owning translations. */
const char *ble_kind_name(ble_kind_t k);

/* The name of an Apple Continuity message type, or NULL when it is one we do
 * not have a name for.
 *
 * NULL rather than a "0x16" string, so the caller decides how to render the
 * unknown case — and these names are protocol names, not prose: AirDrop is
 * AirDrop in every language, so they do not belong in an i18n catalogue. */
const char *ble_apple_type_name(uint8_t type);

/* The name of a 16-bit service UUID, or NULL for one we do not name.
 *
 * A handful, not the SIG's whole assigned-numbers list — that is a file on the
 * card (§10.4), and these few are the ones a scanner meets constantly. NULL
 * rather than a "0x181C" string so the caller decides how to show the unknown
 * case. Names, not translations: "Heart Rate" is what the SIG calls it. */
const char *ble_svc_name(uint16_t uuid);

/* True when the kind is a beacon format that broadcasts its own reference power,
 * meaning scan_distance_m() can use a measured value rather than a guess. */
bool ble_kind_has_tx_reference(ble_kind_t k);

#ifdef __cplusplus
}
#endif
