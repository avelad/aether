#include "odid_container.h"

#include <string.h>

/* The ODID message header packs both fields into one byte: type in the high
 * nibble, protocol version in the low one. A pack announces itself as type 0xF. */
#define ODID_TYPE(hdr)   (((hdr) >> 4) & 0x0F)
#define ODID_MSG_PACK    0x0F

const char *odid_tech_name(odid_tech_t t)
{
    switch (t) {
    case ODID_TECH_BLE_LEGACY:  return "BLE 4 legacy";
    case ODID_TECH_BLE_LR:      return "BLE 5 Long Range";
    case ODID_TECH_WIFI_BEACON: return "Wi-Fi Beacon";
    case ODID_TECH_WIFI_NAN:    return "Wi-Fi NAN";
    case ODID_TECH_COUNT:
    default:                    return "unknown";
    }
}

bool odid_is_pack(const uint8_t *payload, size_t len)
{
    return payload && len >= 1 && ODID_TYPE(payload[0]) == ODID_MSG_PACK;
}

/* A payload is only plausible if its length matches what its header claims. A
 * single message is exactly 25 bytes; a pack declares its own message size and
 * count, and those must multiply out to what actually arrived. Checking this
 * here means the decoder never sees a truncated message it would read past. */
static bool plausible(const uint8_t *p, size_t len)
{
    if (!p || len < 1) return false;

    if (ODID_TYPE(p[0]) == ODID_MSG_PACK) {
        /* header, message size, message count, then the messages */
        if (len < 3) return false;
        size_t msg_size = p[1], count = p[2];
        if (msg_size != ODID_MSG_SIZE) return false;
        if (count < 1 || count > 9) return false;
        return len >= 3 + count * msg_size;
    }
    return len >= ODID_MSG_SIZE;
}

const uint8_t *odid_from_ble_ad(const uint8_t *ad, size_t ad_len, size_t *out_len)
{
    if (!ad || !out_len) return NULL;
    *out_len = 0;

    size_t i = 0;
    while (i < ad_len) {
        uint8_t l = ad[i];
        if (l == 0) break;                       /* end of significant data */
        if (i + 1 + (size_t)l > ad_len) break;   /* claims more than we hold */

        uint8_t type = ad[i + 1];
        const uint8_t *val = ad + i + 2;
        size_t vlen = (size_t)l - 1;

        /* Service Data, 16-bit UUID: two bytes of UUID (little-endian on the
         * wire), then the app code, then the counter, then the payload. */
        if (type == 0x16 && vlen >= 4) {
            uint16_t uuid = (uint16_t)(val[0] | (val[1] << 8));
            if (uuid == ODID_BLE_SVC_UUID && val[2] == ODID_APP_CODE) {
                const uint8_t *payload = val + 4;      /* skip UUID, code, counter */
                size_t plen = vlen - 4;
                if (plausible(payload, plen)) {
                    *out_len = plen;
                    return payload;
                }
                return NULL;   /* the right envelope around the wrong contents */
            }
        }
        i += 1 + (size_t)l;
    }
    return NULL;
}

const uint8_t *odid_from_wifi_ies(const uint8_t *ies, size_t ies_len, size_t *out_len)
{
    /* OUI FA-0B-BC is the one ASTM registered for this; the vendor type that
     * follows separates Remote ID from anything else sent under it. */
    static const uint8_t OUI[3] = {0xFA, 0x0B, 0xBC};

    if (!ies || !out_len) return NULL;
    *out_len = 0;

    size_t i = 0;
    while (i + 2 <= ies_len) {
        uint8_t id = ies[i], l = ies[i + 1];
        if (i + 2 + (size_t)l > ies_len) break;      /* runs past the frame */

        if (id == 0xDD && l >= 5) {                  /* vendor-specific */
            const uint8_t *v = ies + i + 2;
            if (memcmp(v, OUI, 3) == 0 && v[3] == ODID_APP_CODE) {
                /* OUI(3) + vendor type(1) + counter(1), then the payload */
                const uint8_t *payload = v + 5;
                size_t plen = (size_t)l - 5;
                if (plausible(payload, plen)) {
                    *out_len = plen;
                    return payload;
                }
                return NULL;
            }
        }
        i += 2 + (size_t)l;
    }
    return NULL;
}
