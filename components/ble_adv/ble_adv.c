#include "ble_adv.h"

#include <string.h>

/* Advertisements are multi-byte big-endian in every format that matters here
 * (iBeacon, Eddystone), which is the opposite of the little-endian used for
 * UUIDs and company ids in the AD structures themselves. Mixing the two up is
 * the single most common bug in this kind of parser, so both are named. */
static uint16_t be16(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}
static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)((p[1] << 8) | p[0]);
}
static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

/* Device names come off the air under someone else's control and end up on a
 * screen and in logs. Control bytes have no business in either. */
static void copy_name(char *dst, size_t cap, const uint8_t *src, size_t len)
{
    size_t n = len < cap - 1 ? len : cap - 1;
    for (size_t i = 0; i < n; i++) {
        uint8_t c = src[i];
        dst[i] = (c < 0x20 || c == 0x7F) ? '.' : (char)c;
    }
    dst[n] = '\0';
}

/* --------------------------------------------------------------- Eddystone */

static const char *const EDDY_SCHEME[] = {
    "http://www.",
    "https://www.",
    "http://",
    "https://",
};
static const char *const EDDY_SUFFIX[] = {
    ".com/",
    ".org/",
    ".edu/",
    ".net/",
    ".info/",
    ".biz/",
    ".gov/",
    ".com",
    ".org",
    ".edu",
    ".net",
    ".info",
    ".biz",
    ".gov",
};

static void append(char *dst, size_t cap, size_t *at, const char *s)
{
    while (*s && *at < cap - 1) {
        dst[(*at)++] = *s++;
    }
    dst[*at] = '\0';
}

static void eddy_decode_url(ble_adv_t *o, const uint8_t *p, size_t len)
{
    /* p[0] is the scheme, the rest is the compressed URL. */
    if (len < 1) {
        return;
    }
    size_t at = 0;
    o->eddy_url[0] = '\0';
    if (p[0] < sizeof EDDY_SCHEME / sizeof *EDDY_SCHEME) {
        append(o->eddy_url, sizeof o->eddy_url, &at, EDDY_SCHEME[p[0]]);
    }

    for (size_t i = 1; i < len && at < sizeof o->eddy_url - 1; i++) {
        uint8_t c = p[i];
        if (c < sizeof EDDY_SUFFIX / sizeof *EDDY_SUFFIX) {
            append(o->eddy_url, sizeof o->eddy_url, &at, EDDY_SUFFIX[c]);
        } else if (c >= 0x21 && c <= 0x7E) {
            o->eddy_url[at++] = (char)c;
            o->eddy_url[at] = '\0';
        }
        /* 0x0E..0x20 and 0x7F.. are reserved; dropping them is what the spec
         * asks for and is safer than rendering them. */
    }
}

static void parse_eddystone(ble_adv_t *o)
{
    const uint8_t *d = o->svc_data;
    uint8_t n = o->svc_data_len;
    if (n < 1) {
        return;
    }

    switch (d[0]) {
    case BLE_EDDY_UID:
        /* frame, ranging data, 10-byte namespace, 6-byte instance */
        if (n < 18) {
            return;
        }
        o->kind = BLE_KIND_EDDYSTONE_UID;
        o->eddy_tx_0m = (int8_t)d[1];
        break;

    case BLE_EDDY_URL:
        if (n < 3) {
            return;
        }
        o->kind = BLE_KIND_EDDYSTONE_URL;
        o->eddy_tx_0m = (int8_t)d[1];
        eddy_decode_url(o, d + 2, (size_t)(n - 2));
        break;

    case BLE_EDDY_TLM:
        /* frame, version, battery(2), temp(2), adv count(4), uptime(4) */
        if (n < 14) {
            return;
        }
        o->kind = BLE_KIND_EDDYSTONE_TLM;
        o->eddy_batt_mv = be16(d + 2);
        /* 8.8 fixed point, signed. 0x8000 is the documented "not supported",
         * which is NOT the same as -128.0 °C. */
        if (be16(d + 4) != 0x8000) {
            o->has_eddy_temp = true;
            o->eddy_temp_c = (float)(int16_t)be16(d + 4) / 256.0f;
        }
        /* Uptime counts in 0.1 s units, not seconds. */
        o->eddy_uptime_s = be32(d + 10) / 10;
        break;

    case BLE_EDDY_EID:
        if (n < 10) {
            return;
        }
        o->kind = BLE_KIND_EDDYSTONE_EID;
        o->eddy_tx_0m = (int8_t)d[1];
        break;

    default:
        break;
    }
}

/* ------------------------------------------------------------- Apple  data */

static void parse_apple(ble_adv_t *o)
{
    const uint8_t *d = o->mfg_data;
    uint8_t n = o->mfg_data_len;
    if (n < 2) {
        return;
    }

    /* iBeacon is Apple manufacturer data whose first two bytes are exactly
     * 0x02 0x15 — type "proximity beacon", length 21. Everything after is fixed
     * width, so the whole blob must be at least 23 bytes. */
    if (d[0] == 0x02 && d[1] == 0x15 && n >= 23) {
        o->kind = BLE_KIND_IBEACON;
        memcpy(o->ibeacon_uuid, d + 2, 16);
        o->ibeacon_major = be16(d + 18);
        o->ibeacon_minor = be16(d + 20);
        o->ibeacon_tx_1m = (int8_t)d[22];
        return;
    }

    o->apple_type = d[0];
    o->kind = (d[0] == BLE_APPLE_FINDMY) ? BLE_KIND_APPLE_FINDMY : BLE_KIND_APPLE_CONTINUITY;
}

/* ------------------------------------------------------------ classify */

static bool has_uuid16(const ble_adv_t *o, uint16_t u)
{
    for (uint8_t i = 0; i < o->uuid16_count; i++) {
        if (o->uuid16[i] == u) {
            return true;
        }
    }
    return false;
}

static void classify(ble_adv_t *o)
{
    /* Most specific wins. Service data identifies a FORMAT and is checked before
     * manufacturer data, except that Apple's iBeacon lives in manufacturer data
     * and is more specific than anything else Apple sends. */
    if (o->has_svc_data) {
        switch (o->svc_uuid) {
        case BLE_SVC_EDDYSTONE:
            parse_eddystone(o);
            if (o->kind) {
                return;
            }
            break;
        case BLE_SVC_FAST_PAIR:
            o->kind = BLE_KIND_GOOGLE_FAST_PAIR;
            return;
        case BLE_SVC_TILE:
            o->kind = BLE_KIND_TILE;
            return;
        case BLE_SVC_XIAOMI:
            o->kind = BLE_KIND_XIAOMI;
            return;
        case BLE_SVC_FINDMY:
            o->kind = BLE_KIND_APPLE_FINDMY;
            return;
        default:
            break;
        }
    }

    if (o->has_mfg) {
        switch (o->company) {
        case BLE_CO_APPLE:
            parse_apple(o);
            if (o->kind) {
                return;
            }
            break;
        case BLE_CO_MICROSOFT:
            /* Swift Pair is Microsoft's beacon scenario, first byte 0x03. */
            if (o->mfg_data_len >= 1 && o->mfg_data[0] == 0x03) {
                o->kind = BLE_KIND_MS_SWIFT_PAIR;
                return;
            }
            break;
        case BLE_CO_TUYA:
            o->kind = BLE_KIND_TUYA;
            return;
        default:
            break;
        }
    }

    /* A service UUID list is a weaker signal than service data — it says the
     * device offers something, not that it is speaking that format right now. */
    if (has_uuid16(o, BLE_SVC_TILE)) {
        o->kind = BLE_KIND_TILE;
        return;
    }
    if (has_uuid16(o, BLE_SVC_FINDMY)) {
        o->kind = BLE_KIND_APPLE_FINDMY;
        return;
    }
    if (has_uuid16(o, BLE_SVC_FAST_PAIR)) {
        o->kind = BLE_KIND_GOOGLE_FAST_PAIR;
        return;
    }
}

/* ----------------------------------------------------------------- parse */

bool ble_adv_parse(const uint8_t *data, size_t len, ble_adv_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof *out);
    if (!data || len == 0) {
        return false;
    }
    out->raw_ad = data;
    out->raw_ad_len = (uint8_t)(len < BLE_ADV_RAW_MAX ? len : BLE_ADV_RAW_MAX);

    bool understood = false;
    size_t i = 0;

    while (i < len) {
        uint8_t l = data[i];
        /* A zero length terminates the significant data. The rest is padding and
         * must not be parsed — it is uninitialised memory on many stacks. */
        if (l == 0) {
            break;
        }

        /* The length covers the type byte and the value. If it reaches past the
         * buffer the advertisement was cut short (or is lying); either way we
         * stop rather than read what is not ours. */
        if (i + 1 + (size_t)l > len) {
            out->truncated = true;
            break;
        }

        uint8_t type = data[i + 1];
        const uint8_t *val = data + i + 2;
        uint8_t vlen = (uint8_t)(l - 1);       /* may legitimately be 0 */

        switch (type) {
        case BLE_AD_FLAGS:
            if (vlen >= 1) {
                out->has_flags = true;
                out->flags = val[0];
                understood = true;
            }
            break;

        case BLE_AD_COMP_NAME:
        case BLE_AD_SHORT_NAME:
            if (vlen >= 1) {
                out->has_name = true;
                out->name_complete = (type == BLE_AD_COMP_NAME);
                copy_name(out->name, sizeof out->name, val, vlen);
                understood = true;
            }
            break;

        case BLE_AD_TX_POWER:
            if (vlen >= 1) {
                out->has_tx_power = true;
                out->tx_power = (int8_t)val[0];
                understood = true;
            }
            break;

        case BLE_AD_APPEARANCE:
            if (vlen >= 2) {
                out->has_appearance = true;
                out->appearance = le16(val);
                understood = true;
            }
            break;

        case BLE_AD_COMP_UUIDS16:
        case BLE_AD_INCOMP_UUIDS16:
            /* "Complete" is a claim about the list, and a device that sends the
             * incomplete form is telling us absence proves nothing. */
            out->uuid16_complete = (type == BLE_AD_COMP_UUIDS16);
            for (uint8_t k = 0; k + 1 < vlen && out->uuid16_count < BLE_ADV_UUID16_MAX; k += 2) {
                out->uuid16[out->uuid16_count++] = le16(val + k);
            }
            understood = true;
            break;

        case BLE_AD_SVC_DATA_16:
            if (vlen >= 2) {
                out->has_svc_data = true;
                out->svc_uuid = le16(val);
                out->svc_data = val + 2;
                out->svc_data_len = (uint8_t)(vlen - 2);
                understood = true;
            }
            break;

        case BLE_AD_MFG_DATA:
            if (vlen >= 2) {
                out->has_mfg = true;
                out->company = le16(val);
                out->mfg_data = val + 2;
                out->mfg_data_len = (uint8_t)(vlen - 2);
                understood = true;
            }
            break;

        default:
            /* Unknown AD types are skipped, never fatal: the spec grows and a
             * scanner that chokes on a new type is a scanner that goes blind. */
            break;
        }

        i += 1 + (size_t)l;
    }

    classify(out);
    return understood;
}

/* ----------------------------------------------------------------- names */

const char *ble_kind_name(ble_kind_t k)
{
    switch (k) {
    case BLE_KIND_IBEACON:
        return "iBeacon";
    case BLE_KIND_EDDYSTONE_UID:
        return "Eddystone-UID";
    case BLE_KIND_EDDYSTONE_URL:
        return "Eddystone-URL";
    case BLE_KIND_EDDYSTONE_TLM:
        return "Eddystone-TLM";
    case BLE_KIND_EDDYSTONE_EID:
        return "Eddystone-EID";
    case BLE_KIND_APPLE_CONTINUITY:
        return "Apple Continuity";
    case BLE_KIND_APPLE_FINDMY:
        return "Apple Find My";
    case BLE_KIND_MS_SWIFT_PAIR:
        return "Microsoft Swift Pair";
    case BLE_KIND_GOOGLE_FAST_PAIR:
        return "Google Fast Pair";
    case BLE_KIND_TILE:
        return "Tile";
    case BLE_KIND_XIAOMI:
        return "Xiaomi";
    case BLE_KIND_TUYA:
        return "Tuya";
    case BLE_KIND_UNKNOWN:
    case BLE_KIND_COUNT:
    default:
        return "Unknown";
    }
}

const char *ble_apple_type_name(uint8_t type)
{
    /* Reverse-engineered, like everything else Continuity — see the note at the
     * top of the header. Only the types worth naming on a screen; the rest
     * render as hex, which is honest about not knowing. */
    switch (type) {
    case BLE_APPLE_AIRPRINT:
        return "AirPrint";
    case BLE_APPLE_AIRDROP:
        return "AirDrop";
    case BLE_APPLE_PROXIMITY_PAIR:
        return "Proximity Pair";
    case BLE_APPLE_HANDOFF:
        return "Handoff";
    case BLE_APPLE_NEARBY_ACTION:
        return "Nearby Action";
    case BLE_APPLE_NEARBY_INFO:
        return "Nearby Info";
    case BLE_APPLE_FINDMY:
        return "Find My";
    default:
        return NULL;
    }
}

const char *ble_svc_name(uint16_t uuid)
{
    switch (uuid) {
    /* The GATT services a passive scan meets over and over. */
    case 0x1800:
        return "Generic Access";
    case 0x1801:
        return "Generic Attribute";
    case 0x180A:
        return "Device Information";
    case 0x180D:
        return "Heart Rate";
    case 0x180F:
        return "Battery";
    case 0x1812:
        return "HID";
    case 0x1826:
        return "Fitness Machine";
    case 0x181A:
        return "Environmental Sensing";
    case 0x1809:
        return "Health Thermometer";
    case 0x1808:
        return "Glucose";
    case 0x1816:
        return "Cycling Speed";
    case 0x1818:
        return "Cycling Power";
    case 0x1819:
        return "Location and Navigation";
    case 0xFE59:
        return "Nordic DFU";
    /* And the vendor formats that identify a device rather than a capability;
     * the constants are already named at the top of the header. */
    case BLE_SVC_EDDYSTONE:
        return "Eddystone";
    case BLE_SVC_FAST_PAIR:
        return "Google Fast Pair";
    case BLE_SVC_TILE:
        return "Tile";
    case BLE_SVC_XIAOMI:
        return "Xiaomi MiBeacon";
    case BLE_SVC_FINDMY:
        return "Apple Find My";
    default:
        return NULL;
    }
}

bool ble_kind_has_tx_reference(ble_kind_t k)
{
    /* iBeacon advertises power at 1 m; Eddystone advertises power at 0 m and
     * needs a -41 dB correction before it means the same thing. Both beat
     * guessing, which is the point of asking. */
    return k == BLE_KIND_IBEACON || k == BLE_KIND_EDDYSTONE_UID || k == BLE_KIND_EDDYSTONE_URL ||
           k == BLE_KIND_EDDYSTONE_EID;
}
