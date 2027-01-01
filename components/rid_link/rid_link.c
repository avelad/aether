#include "rid_link.h"

#include <string.h>

/* ==========================================================================
 * CRC-16/CCITT-FALSE, by table: frames are 1.5 KB and arrive hundreds of times
 * a second, so the 512-byte table pays for itself (see the table, further
 * down, for what was measured). It reproduces the test vectors exactly.
 * ========================================================================== */
size_t rid_link_ble_obs_encode(const rid_link_ble_obs_t *o, uint8_t *out, size_t cap)
{
    if (o == NULL || out == NULL) {
        return 0;
    }
    if (o->adv_len > RID_LINK_BLE_ADV_MAX) {
        return 0;
    }
    const size_t n = RID_LINK_BLE_OBS_HDR + o->adv_len;
    if (cap < n) {
        return 0;
    }

    memcpy(out, o->addr, 6);
    out[6] = o->addr_type;
    out[7] = (uint8_t)o->rssi;
    out[8] = o->flags;
    out[9] = o->adv_len;
    if (o->adv_len) {
        memcpy(out + RID_LINK_BLE_OBS_HDR, o->adv, o->adv_len);
    }
    return n;
}

bool rid_link_ble_obs_decode(const uint8_t *in, size_t len, rid_link_ble_obs_t *o)
{
    if (in == NULL || o == NULL || len < RID_LINK_BLE_OBS_HDR) {
        return false;
    }

    const uint8_t adv_len = in[9];
    /* THE LENGTH BYTE IS NOT EVIDENCE. It came off the wire; the frame it
     * arrived in is what says how many bytes there really are. A record
     * claiming more than it carries is refused rather than read past. */
    if (adv_len > RID_LINK_BLE_ADV_MAX) {
        return false;
    }
    if (len < (size_t)RID_LINK_BLE_OBS_HDR + adv_len) {
        return false;
    }

    memset(o, 0, sizeof *o);
    memcpy(o->addr, in, 6);
    o->addr_type = in[6];
    o->rssi = (int8_t)in[7];
    o->flags = in[8];
    o->adv_len = adv_len;
    if (adv_len) {
        memcpy(o->adv, in + RID_LINK_BLE_OBS_HDR, adv_len);
    }
    return true;
}

size_t rid_link_wifi_obs_encode(const rid_link_wifi_obs_t *o, uint8_t *out, size_t cap)
{
    if (o == NULL || out == NULL) {
        return 0;
    }
    if (o->ssid_len > RID_LINK_SSID_MAX) {
        return 0;
    }
    const size_t n = RID_LINK_WIFI_OBS_HDR + o->ssid_len;
    if (cap < n) {
        return 0;
    }

    memcpy(out, o->bssid, 6);
    out[6] = (uint8_t)o->rssi;
    out[7] = o->channel;
    out[8] = o->band;
    out[9] = o->auth;
    out[10] = o->phy;
    out[11] = o->sec;
    out[12] = (uint8_t)(o->width_mhz & 0xFF);
    out[13] = (uint8_t)(o->width_mhz >> 8);
    out[14] = o->hidden ? 1 : 0;
    out[15] = o->ssid_len;
    if (o->ssid_len) {
        memcpy(out + RID_LINK_WIFI_OBS_HDR, o->ssid, o->ssid_len);
    }
    return n;
}

bool rid_link_wifi_obs_decode(const uint8_t *in, size_t len, rid_link_wifi_obs_t *o)
{
    if (in == NULL || o == NULL || len < RID_LINK_WIFI_OBS_HDR) {
        return false;
    }

    const uint8_t ssid_len = in[15];
    /* The length byte came off the wire; the frame is what says how much there
     * really is. A record claiming more than it carries is refused. */
    if (ssid_len > RID_LINK_SSID_MAX) {
        return false;
    }
    if (len < (size_t)RID_LINK_WIFI_OBS_HDR + ssid_len) {
        return false;
    }

    memset(o, 0, sizeof *o);
    memcpy(o->bssid, in, 6);
    o->rssi = (int8_t)in[6];
    o->channel = in[7];
    o->band = in[8];
    o->auth = in[9];
    o->phy = in[10];
    o->sec = in[11];
    o->width_mhz = (uint16_t)(in[12] | ((uint16_t)in[13] << 8));
    o->hidden = in[14] != 0;
    o->ssid_len = ssid_len;
    if (ssid_len) {
        memcpy(o->ssid, in + RID_LINK_WIFI_OBS_HDR, ssid_len);
    }
    return true;
}

size_t rid_link_odid_encode(const rid_link_odid_t *o, uint8_t *out, size_t cap)
{
    if (o == NULL || out == NULL) {
        return 0;
    }
    if (o->len > RID_LINK_ODID_MAX) {
        return 0;
    }
    const size_t n = RID_LINK_ODID_HDR + o->len;
    if (cap < n) {
        return 0;
    }

    memcpy(out, o->addr, 6);
    out[6] = (uint8_t)o->rssi;
    out[7] = o->tech;
    out[8] = o->channel;
    out[9] = o->len;
    if (o->len) {
        memcpy(out + RID_LINK_ODID_HDR, o->data, o->len);
    }
    return n;
}

bool rid_link_odid_decode(const uint8_t *in, size_t len, rid_link_odid_t *o)
{
    if (in == NULL || o == NULL || len < RID_LINK_ODID_HDR) {
        return false;
    }

    const uint8_t n = in[9];
    if (n > RID_LINK_ODID_MAX) {
        return false;
    }
    if (len < (size_t)RID_LINK_ODID_HDR + n) {
        return false;
    }

    memset(o, 0, sizeof *o);
    memcpy(o->addr, in, 6);
    o->rssi = (int8_t)in[6];
    o->tech = in[7];
    o->channel = in[8];
    o->len = n;
    if (n) {
        memcpy(o->data, in + RID_LINK_ODID_HDR, n);
    }
    return true;
}

size_t rid_link_sta_encode(const rid_link_sta_t *st, uint8_t *out, size_t cap)
{
    if (st == NULL || out == NULL) {
        return 0;
    }
    uint8_t n = st->ssid_len;
    if (n > sizeof st->ssid - 1) {
        n = (uint8_t)(sizeof st->ssid - 1);
    }
    if (cap < (size_t)RID_LINK_STA_HDR + n) {
        return 0;
    }

    out[0] = st->state;
    out[1] = st->reason;
    memcpy(out + 2, st->mac, 6);
    out[8] = (uint8_t)st->rssi;
    out[9] = st->phy;
    out[10] = st->channel;
    if (n) {
        memcpy(out + RID_LINK_STA_HDR, st->ssid, n);
    }
    return (size_t)RID_LINK_STA_HDR + n;
}

bool rid_link_sta_decode(const uint8_t *in, size_t len, rid_link_sta_t *st)
{
    if (in == NULL || st == NULL || len < RID_LINK_STA_HDR) {
        return false;
    }

    /* The SSID is whatever is left, and 32 octets is all it may be. A record
     * claiming more than the frame carries is refused rather than read past --
     * the same rule as every other body here, and it matters more for this one
     * because an SSID is 32 bytes chosen by a stranger. */
    size_t n = len - RID_LINK_STA_HDR;
    if (n > sizeof st->ssid - 1) {
        return false;
    }

    memset(st, 0, sizeof *st);
    st->state = in[0];
    st->reason = in[1];
    memcpy(st->mac, in + 2, 6);
    st->rssi = (int8_t)in[8];
    st->phy = in[9];
    st->channel = in[10];
    st->ssid_len = (uint8_t)n;
    if (n) {
        memcpy(st->ssid, in + RID_LINK_STA_HDR, n);
    }
    st->ssid[n] = '\0';
    return true;
}

size_t rid_link_sta_join_encode(const rid_link_sta_join_t *j, uint8_t *out, size_t cap)
{
    if (j == NULL || out == NULL) {
        return 0;
    }
    if (j->ssid == NULL || j->ssid_len == 0 || j->ssid_len > 32) {
        return 0;
    }
    if (j->pass_len > RID_LINK_STA_PASS_MAX) {
        return 0;
    }
    if (j->ident_len > RID_LINK_STA_IDENT_MAX || j->user_len > RID_LINK_STA_IDENT_MAX) {
        return 0;
    }
    if (j->ident_len && !j->user_len) {
        return 0;
    }
    if ((j->pass_len && !j->pass) || (j->ident_len && !j->ident) || (j->user_len && !j->user)) {
        return 0;
    }

    const size_t need =
        1u + j->ssid_len + 1u + j->pass_len + (j->user_len ? 2u + j->ident_len + j->user_len : 0u);
    if (cap < need) {
        return 0;
    }

    size_t n = 0;
    out[n++] = j->ssid_len;
    memcpy(out + n, j->ssid, j->ssid_len);
    n += j->ssid_len;
    out[n++] = j->pass_len;
    if (j->pass_len) {
        memcpy(out + n, j->pass, j->pass_len);
        n += j->pass_len;
    }
    if (j->user_len) {
        out[n++] = j->ident_len;
        if (j->ident_len) {
            memcpy(out + n, j->ident, j->ident_len);
            n += j->ident_len;
        }
        out[n++] = j->user_len;
        memcpy(out + n, j->user, j->user_len);
        n += j->user_len;
    }
    return n;
}

bool rid_link_sta_join_decode(const uint8_t *in, size_t len, rid_link_sta_join_t *j)
{
    if (in == NULL || j == NULL) {
        return false;
    }
    memset(j, 0, sizeof *j);

    size_t at = 0;
    if (len < 2) {
        return false;
    }
    const size_t slen = in[at++];
    if (slen == 0 || slen > 32 || len < at + slen + 1) {
        return false;
    }
    j->ssid = in + at;
    j->ssid_len = (uint8_t)slen;
    at += slen;

    const size_t plen = in[at++];
    if (plen > RID_LINK_STA_PASS_MAX || len < at + plen) {
        return false;
    }
    j->pass = in + at;
    j->pass_len = (uint8_t)plen;
    at += plen;

    if (len == at) {
        return true;          /* no tail: a personal or open join */
    }

    const size_t ilen = in[at++];
    if (ilen > RID_LINK_STA_IDENT_MAX || len < at + ilen + 1) {
        return false;
    }
    j->ident = in + at;
    j->ident_len = (uint8_t)ilen;
    at += ilen;

    const size_t ulen = in[at++];
    if (ulen == 0 || ulen > RID_LINK_STA_IDENT_MAX || len != at + ulen) {
        return false;
    }
    j->user = in + at;
    j->user_len = (uint8_t)ulen;
    return true;
}

size_t rid_link_gatt_encode(const rid_link_gatt_t *g, uint8_t *out, size_t cap)
{
    if (g == NULL || out == NULL) {
        return 0;
    }
    if (g->len > RID_LINK_GATT_TEXT_MAX) {
        return 0;
    }
    const size_t n = RID_LINK_GATT_HDR + g->len;
    if (cap < n) {
        return 0;
    }

    out[0] = g->seq;
    out[1] = g->kind;
    out[2] = g->a;
    out[3] = g->b;
    out[4] = g->props;
    out[5] = g->len;
    if (g->len) {
        memcpy(out + RID_LINK_GATT_HDR, g->text, g->len);
    }
    return n;
}

bool rid_link_gatt_decode(const uint8_t *in, size_t len, rid_link_gatt_t *g)
{
    if (in == NULL || g == NULL || len < RID_LINK_GATT_HDR) {
        return false;
    }

    const uint8_t tlen = in[5];
    /* The length byte came off the wire; the frame is what says how much there
     * really is. A record claiming more than it carries is refused, like every
     * other body in this protocol. */
    if (tlen > RID_LINK_GATT_TEXT_MAX) {
        return false;
    }
    if (len < (size_t)RID_LINK_GATT_HDR + tlen) {
        return false;
    }

    memset(g, 0, sizeof *g);
    g->seq = in[0];
    g->kind = in[1];
    g->a = in[2];
    g->b = in[3];
    g->props = in[4];
    g->len = tlen;
    if (tlen) {
        memcpy(g->text, in + RID_LINK_GATT_HDR, tlen);
    }
    return true;
}

/* A TABLE, BECAUSE THE BITWISE FORM IS THE SLOWEST THING ON THE LINK.
 *
 * The textbook bit-by-bit form -- eight shift-and-xor rounds per byte -- is
 * twelve thousand inner iterations per 1.5 KB frame, on BOTH chips, once to
 * send and once to receive. Measured with the link test, the bitwise form
 * costs the P4 781 ms of a 2012 ms window in COBS-plus-CRC -- 39 per cent of
 * the whole measurement -- and limits the C6 to 1082 frames in that window.
 * The bus is not the limit; this is.
 *
 * Same polynomial (CCITT, 0x1021, MSB first) and the same 0xFFFF seed as the
 * bitwise form, against which the table was verified on 1200 random vectors;
 * test/host covers it besides.
 *
 * 512 bytes of rodata for roughly a tenfold reduction: one lookup and one xor
 * per byte instead of eight conditional shifts. */
static const uint16_t CRC16_TAB[256] = {
    0x0000,
    0x1021,
    0x2042,
    0x3063,
    0x4084,
    0x50A5,
    0x60C6,
    0x70E7,
    0x8108,
    0x9129,
    0xA14A,
    0xB16B,
    0xC18C,
    0xD1AD,
    0xE1CE,
    0xF1EF,
    0x1231,
    0x0210,
    0x3273,
    0x2252,
    0x52B5,
    0x4294,
    0x72F7,
    0x62D6,
    0x9339,
    0x8318,
    0xB37B,
    0xA35A,
    0xD3BD,
    0xC39C,
    0xF3FF,
    0xE3DE,
    0x2462,
    0x3443,
    0x0420,
    0x1401,
    0x64E6,
    0x74C7,
    0x44A4,
    0x5485,
    0xA56A,
    0xB54B,
    0x8528,
    0x9509,
    0xE5EE,
    0xF5CF,
    0xC5AC,
    0xD58D,
    0x3653,
    0x2672,
    0x1611,
    0x0630,
    0x76D7,
    0x66F6,
    0x5695,
    0x46B4,
    0xB75B,
    0xA77A,
    0x9719,
    0x8738,
    0xF7DF,
    0xE7FE,
    0xD79D,
    0xC7BC,
    0x48C4,
    0x58E5,
    0x6886,
    0x78A7,
    0x0840,
    0x1861,
    0x2802,
    0x3823,
    0xC9CC,
    0xD9ED,
    0xE98E,
    0xF9AF,
    0x8948,
    0x9969,
    0xA90A,
    0xB92B,
    0x5AF5,
    0x4AD4,
    0x7AB7,
    0x6A96,
    0x1A71,
    0x0A50,
    0x3A33,
    0x2A12,
    0xDBFD,
    0xCBDC,
    0xFBBF,
    0xEB9E,
    0x9B79,
    0x8B58,
    0xBB3B,
    0xAB1A,
    0x6CA6,
    0x7C87,
    0x4CE4,
    0x5CC5,
    0x2C22,
    0x3C03,
    0x0C60,
    0x1C41,
    0xEDAE,
    0xFD8F,
    0xCDEC,
    0xDDCD,
    0xAD2A,
    0xBD0B,
    0x8D68,
    0x9D49,
    0x7E97,
    0x6EB6,
    0x5ED5,
    0x4EF4,
    0x3E13,
    0x2E32,
    0x1E51,
    0x0E70,
    0xFF9F,
    0xEFBE,
    0xDFDD,
    0xCFFC,
    0xBF1B,
    0xAF3A,
    0x9F59,
    0x8F78,
    0x9188,
    0x81A9,
    0xB1CA,
    0xA1EB,
    0xD10C,
    0xC12D,
    0xF14E,
    0xE16F,
    0x1080,
    0x00A1,
    0x30C2,
    0x20E3,
    0x5004,
    0x4025,
    0x7046,
    0x6067,
    0x83B9,
    0x9398,
    0xA3FB,
    0xB3DA,
    0xC33D,
    0xD31C,
    0xE37F,
    0xF35E,
    0x02B1,
    0x1290,
    0x22F3,
    0x32D2,
    0x4235,
    0x5214,
    0x6277,
    0x7256,
    0xB5EA,
    0xA5CB,
    0x95A8,
    0x8589,
    0xF56E,
    0xE54F,
    0xD52C,
    0xC50D,
    0x34E2,
    0x24C3,
    0x14A0,
    0x0481,
    0x7466,
    0x6447,
    0x5424,
    0x4405,
    0xA7DB,
    0xB7FA,
    0x8799,
    0x97B8,
    0xE75F,
    0xF77E,
    0xC71D,
    0xD73C,
    0x26D3,
    0x36F2,
    0x0691,
    0x16B0,
    0x6657,
    0x7676,
    0x4615,
    0x5634,
    0xD94C,
    0xC96D,
    0xF90E,
    0xE92F,
    0x99C8,
    0x89E9,
    0xB98A,
    0xA9AB,
    0x5844,
    0x4865,
    0x7806,
    0x6827,
    0x18C0,
    0x08E1,
    0x3882,
    0x28A3,
    0xCB7D,
    0xDB5C,
    0xEB3F,
    0xFB1E,
    0x8BF9,
    0x9BD8,
    0xABBB,
    0xBB9A,
    0x4A75,
    0x5A54,
    0x6A37,
    0x7A16,
    0x0AF1,
    0x1AD0,
    0x2AB3,
    0x3A92,
    0xFD2E,
    0xED0F,
    0xDD6C,
    0xCD4D,
    0xBDAA,
    0xAD8B,
    0x9DE8,
    0x8DC9,
    0x7C26,
    0x6C07,
    0x5C64,
    0x4C45,
    0x3CA2,
    0x2C83,
    0x1CE0,
    0x0CC1,
    0xEF1F,
    0xFF3E,
    0xCF5D,
    0xDF7C,
    0xAF9B,
    0xBFBA,
    0x8FD9,
    0x9FF8,
    0x6E17,
    0x7E36,
    0x4E55,
    0x5E74,
    0x2E93,
    0x3EB2,
    0x0ED1,
    0x1EF0,
};

/* FOUR BYTES A STEP, BECAUSE ONE WAS STILL TOO SLOW ON THE CO-PROCESSOR.
 *
 * The byte-at-a-time table above is one dependent lookup per byte, and on the
 * C6 -- 160 MHz, every Ethernet frame the P4 receives over Wi-Fi framed here --
 * MEASURED at 125 us per 1514-byte frame, 13 cycles a byte. With COBS beside it
 * that capped the station at about 3200 frames a second of CPU before the radio
 * or the bus had any say.
 *
 * Slicing: a 16-bit CRC is only mixed into the first two bytes of a step, so
 * four bytes need four INDEPENDENT lookups -- TAB3 and TAB2 for the bytes the
 * CRC folds into, TAB1 and CRC16_TAB for the two that follow -- where TABk is
 * CRC16_TAB advanced over k zero bytes:
 *
 *     TABk[i] = (TABk-1[i] << 8) ^ CRC16_TAB[TABk-1[i] >> 8]
 *
 * Generated from the polynomial, checked against the bytewise form on random
 * vectors before it was pasted here, and test/host compares both against a
 * bit-by-bit reference written from the polynomial alone. Same CRC, so every
 * frame either firmware ever produced still checks. 1.5 KB more rodata. */
static const uint16_t CRC16_TAB1[256] = {
    0x0000,
    0x3331,
    0x6662,
    0x5553,
    0xCCC4,
    0xFFF5,
    0xAAA6,
    0x9997,
    0x89A9,
    0xBA98,
    0xEFCB,
    0xDCFA,
    0x456D,
    0x765C,
    0x230F,
    0x103E,
    0x0373,
    0x3042,
    0x6511,
    0x5620,
    0xCFB7,
    0xFC86,
    0xA9D5,
    0x9AE4,
    0x8ADA,
    0xB9EB,
    0xECB8,
    0xDF89,
    0x461E,
    0x752F,
    0x207C,
    0x134D,
    0x06E6,
    0x35D7,
    0x6084,
    0x53B5,
    0xCA22,
    0xF913,
    0xAC40,
    0x9F71,
    0x8F4F,
    0xBC7E,
    0xE92D,
    0xDA1C,
    0x438B,
    0x70BA,
    0x25E9,
    0x16D8,
    0x0595,
    0x36A4,
    0x63F7,
    0x50C6,
    0xC951,
    0xFA60,
    0xAF33,
    0x9C02,
    0x8C3C,
    0xBF0D,
    0xEA5E,
    0xD96F,
    0x40F8,
    0x73C9,
    0x269A,
    0x15AB,
    0x0DCC,
    0x3EFD,
    0x6BAE,
    0x589F,
    0xC108,
    0xF239,
    0xA76A,
    0x945B,
    0x8465,
    0xB754,
    0xE207,
    0xD136,
    0x48A1,
    0x7B90,
    0x2EC3,
    0x1DF2,
    0x0EBF,
    0x3D8E,
    0x68DD,
    0x5BEC,
    0xC27B,
    0xF14A,
    0xA419,
    0x9728,
    0x8716,
    0xB427,
    0xE174,
    0xD245,
    0x4BD2,
    0x78E3,
    0x2DB0,
    0x1E81,
    0x0B2A,
    0x381B,
    0x6D48,
    0x5E79,
    0xC7EE,
    0xF4DF,
    0xA18C,
    0x92BD,
    0x8283,
    0xB1B2,
    0xE4E1,
    0xD7D0,
    0x4E47,
    0x7D76,
    0x2825,
    0x1B14,
    0x0859,
    0x3B68,
    0x6E3B,
    0x5D0A,
    0xC49D,
    0xF7AC,
    0xA2FF,
    0x91CE,
    0x81F0,
    0xB2C1,
    0xE792,
    0xD4A3,
    0x4D34,
    0x7E05,
    0x2B56,
    0x1867,
    0x1B98,
    0x28A9,
    0x7DFA,
    0x4ECB,
    0xD75C,
    0xE46D,
    0xB13E,
    0x820F,
    0x9231,
    0xA100,
    0xF453,
    0xC762,
    0x5EF5,
    0x6DC4,
    0x3897,
    0x0BA6,
    0x18EB,
    0x2BDA,
    0x7E89,
    0x4DB8,
    0xD42F,
    0xE71E,
    0xB24D,
    0x817C,
    0x9142,
    0xA273,
    0xF720,
    0xC411,
    0x5D86,
    0x6EB7,
    0x3BE4,
    0x08D5,
    0x1D7E,
    0x2E4F,
    0x7B1C,
    0x482D,
    0xD1BA,
    0xE28B,
    0xB7D8,
    0x84E9,
    0x94D7,
    0xA7E6,
    0xF2B5,
    0xC184,
    0x5813,
    0x6B22,
    0x3E71,
    0x0D40,
    0x1E0D,
    0x2D3C,
    0x786F,
    0x4B5E,
    0xD2C9,
    0xE1F8,
    0xB4AB,
    0x879A,
    0x97A4,
    0xA495,
    0xF1C6,
    0xC2F7,
    0x5B60,
    0x6851,
    0x3D02,
    0x0E33,
    0x1654,
    0x2565,
    0x7036,
    0x4307,
    0xDA90,
    0xE9A1,
    0xBCF2,
    0x8FC3,
    0x9FFD,
    0xACCC,
    0xF99F,
    0xCAAE,
    0x5339,
    0x6008,
    0x355B,
    0x066A,
    0x1527,
    0x2616,
    0x7345,
    0x4074,
    0xD9E3,
    0xEAD2,
    0xBF81,
    0x8CB0,
    0x9C8E,
    0xAFBF,
    0xFAEC,
    0xC9DD,
    0x504A,
    0x637B,
    0x3628,
    0x0519,
    0x10B2,
    0x2383,
    0x76D0,
    0x45E1,
    0xDC76,
    0xEF47,
    0xBA14,
    0x8925,
    0x991B,
    0xAA2A,
    0xFF79,
    0xCC48,
    0x55DF,
    0x66EE,
    0x33BD,
    0x008C,
    0x13C1,
    0x20F0,
    0x75A3,
    0x4692,
    0xDF05,
    0xEC34,
    0xB967,
    0x8A56,
    0x9A68,
    0xA959,
    0xFC0A,
    0xCF3B,
    0x56AC,
    0x659D,
    0x30CE,
    0x03FF,
};
static const uint16_t CRC16_TAB2[256] = {
    0x0000,
    0x3730,
    0x6E60,
    0x5950,
    0xDCC0,
    0xEBF0,
    0xB2A0,
    0x8590,
    0xA9A1,
    0x9E91,
    0xC7C1,
    0xF0F1,
    0x7561,
    0x4251,
    0x1B01,
    0x2C31,
    0x4363,
    0x7453,
    0x2D03,
    0x1A33,
    0x9FA3,
    0xA893,
    0xF1C3,
    0xC6F3,
    0xEAC2,
    0xDDF2,
    0x84A2,
    0xB392,
    0x3602,
    0x0132,
    0x5862,
    0x6F52,
    0x86C6,
    0xB1F6,
    0xE8A6,
    0xDF96,
    0x5A06,
    0x6D36,
    0x3466,
    0x0356,
    0x2F67,
    0x1857,
    0x4107,
    0x7637,
    0xF3A7,
    0xC497,
    0x9DC7,
    0xAAF7,
    0xC5A5,
    0xF295,
    0xABC5,
    0x9CF5,
    0x1965,
    0x2E55,
    0x7705,
    0x4035,
    0x6C04,
    0x5B34,
    0x0264,
    0x3554,
    0xB0C4,
    0x87F4,
    0xDEA4,
    0xE994,
    0x1DAD,
    0x2A9D,
    0x73CD,
    0x44FD,
    0xC16D,
    0xF65D,
    0xAF0D,
    0x983D,
    0xB40C,
    0x833C,
    0xDA6C,
    0xED5C,
    0x68CC,
    0x5FFC,
    0x06AC,
    0x319C,
    0x5ECE,
    0x69FE,
    0x30AE,
    0x079E,
    0x820E,
    0xB53E,
    0xEC6E,
    0xDB5E,
    0xF76F,
    0xC05F,
    0x990F,
    0xAE3F,
    0x2BAF,
    0x1C9F,
    0x45CF,
    0x72FF,
    0x9B6B,
    0xAC5B,
    0xF50B,
    0xC23B,
    0x47AB,
    0x709B,
    0x29CB,
    0x1EFB,
    0x32CA,
    0x05FA,
    0x5CAA,
    0x6B9A,
    0xEE0A,
    0xD93A,
    0x806A,
    0xB75A,
    0xD808,
    0xEF38,
    0xB668,
    0x8158,
    0x04C8,
    0x33F8,
    0x6AA8,
    0x5D98,
    0x71A9,
    0x4699,
    0x1FC9,
    0x28F9,
    0xAD69,
    0x9A59,
    0xC309,
    0xF439,
    0x3B5A,
    0x0C6A,
    0x553A,
    0x620A,
    0xE79A,
    0xD0AA,
    0x89FA,
    0xBECA,
    0x92FB,
    0xA5CB,
    0xFC9B,
    0xCBAB,
    0x4E3B,
    0x790B,
    0x205B,
    0x176B,
    0x7839,
    0x4F09,
    0x1659,
    0x2169,
    0xA4F9,
    0x93C9,
    0xCA99,
    0xFDA9,
    0xD198,
    0xE6A8,
    0xBFF8,
    0x88C8,
    0x0D58,
    0x3A68,
    0x6338,
    0x5408,
    0xBD9C,
    0x8AAC,
    0xD3FC,
    0xE4CC,
    0x615C,
    0x566C,
    0x0F3C,
    0x380C,
    0x143D,
    0x230D,
    0x7A5D,
    0x4D6D,
    0xC8FD,
    0xFFCD,
    0xA69D,
    0x91AD,
    0xFEFF,
    0xC9CF,
    0x909F,
    0xA7AF,
    0x223F,
    0x150F,
    0x4C5F,
    0x7B6F,
    0x575E,
    0x606E,
    0x393E,
    0x0E0E,
    0x8B9E,
    0xBCAE,
    0xE5FE,
    0xD2CE,
    0x26F7,
    0x11C7,
    0x4897,
    0x7FA7,
    0xFA37,
    0xCD07,
    0x9457,
    0xA367,
    0x8F56,
    0xB866,
    0xE136,
    0xD606,
    0x5396,
    0x64A6,
    0x3DF6,
    0x0AC6,
    0x6594,
    0x52A4,
    0x0BF4,
    0x3CC4,
    0xB954,
    0x8E64,
    0xD734,
    0xE004,
    0xCC35,
    0xFB05,
    0xA255,
    0x9565,
    0x10F5,
    0x27C5,
    0x7E95,
    0x49A5,
    0xA031,
    0x9701,
    0xCE51,
    0xF961,
    0x7CF1,
    0x4BC1,
    0x1291,
    0x25A1,
    0x0990,
    0x3EA0,
    0x67F0,
    0x50C0,
    0xD550,
    0xE260,
    0xBB30,
    0x8C00,
    0xE352,
    0xD462,
    0x8D32,
    0xBA02,
    0x3F92,
    0x08A2,
    0x51F2,
    0x66C2,
    0x4AF3,
    0x7DC3,
    0x2493,
    0x13A3,
    0x9633,
    0xA103,
    0xF853,
    0xCF63,
};
static const uint16_t CRC16_TAB3[256] = {
    0x0000,
    0x76B4,
    0xED68,
    0x9BDC,
    0xCAF1,
    0xBC45,
    0x2799,
    0x512D,
    0x85C3,
    0xF377,
    0x68AB,
    0x1E1F,
    0x4F32,
    0x3986,
    0xA25A,
    0xD4EE,
    0x1BA7,
    0x6D13,
    0xF6CF,
    0x807B,
    0xD156,
    0xA7E2,
    0x3C3E,
    0x4A8A,
    0x9E64,
    0xE8D0,
    0x730C,
    0x05B8,
    0x5495,
    0x2221,
    0xB9FD,
    0xCF49,
    0x374E,
    0x41FA,
    0xDA26,
    0xAC92,
    0xFDBF,
    0x8B0B,
    0x10D7,
    0x6663,
    0xB28D,
    0xC439,
    0x5FE5,
    0x2951,
    0x787C,
    0x0EC8,
    0x9514,
    0xE3A0,
    0x2CE9,
    0x5A5D,
    0xC181,
    0xB735,
    0xE618,
    0x90AC,
    0x0B70,
    0x7DC4,
    0xA92A,
    0xDF9E,
    0x4442,
    0x32F6,
    0x63DB,
    0x156F,
    0x8EB3,
    0xF807,
    0x6E9C,
    0x1828,
    0x83F4,
    0xF540,
    0xA46D,
    0xD2D9,
    0x4905,
    0x3FB1,
    0xEB5F,
    0x9DEB,
    0x0637,
    0x7083,
    0x21AE,
    0x571A,
    0xCCC6,
    0xBA72,
    0x753B,
    0x038F,
    0x9853,
    0xEEE7,
    0xBFCA,
    0xC97E,
    0x52A2,
    0x2416,
    0xF0F8,
    0x864C,
    0x1D90,
    0x6B24,
    0x3A09,
    0x4CBD,
    0xD761,
    0xA1D5,
    0x59D2,
    0x2F66,
    0xB4BA,
    0xC20E,
    0x9323,
    0xE597,
    0x7E4B,
    0x08FF,
    0xDC11,
    0xAAA5,
    0x3179,
    0x47CD,
    0x16E0,
    0x6054,
    0xFB88,
    0x8D3C,
    0x4275,
    0x34C1,
    0xAF1D,
    0xD9A9,
    0x8884,
    0xFE30,
    0x65EC,
    0x1358,
    0xC7B6,
    0xB102,
    0x2ADE,
    0x5C6A,
    0x0D47,
    0x7BF3,
    0xE02F,
    0x969B,
    0xDD38,
    0xAB8C,
    0x3050,
    0x46E4,
    0x17C9,
    0x617D,
    0xFAA1,
    0x8C15,
    0x58FB,
    0x2E4F,
    0xB593,
    0xC327,
    0x920A,
    0xE4BE,
    0x7F62,
    0x09D6,
    0xC69F,
    0xB02B,
    0x2BF7,
    0x5D43,
    0x0C6E,
    0x7ADA,
    0xE106,
    0x97B2,
    0x435C,
    0x35E8,
    0xAE34,
    0xD880,
    0x89AD,
    0xFF19,
    0x64C5,
    0x1271,
    0xEA76,
    0x9CC2,
    0x071E,
    0x71AA,
    0x2087,
    0x5633,
    0xCDEF,
    0xBB5B,
    0x6FB5,
    0x1901,
    0x82DD,
    0xF469,
    0xA544,
    0xD3F0,
    0x482C,
    0x3E98,
    0xF1D1,
    0x8765,
    0x1CB9,
    0x6A0D,
    0x3B20,
    0x4D94,
    0xD648,
    0xA0FC,
    0x7412,
    0x02A6,
    0x997A,
    0xEFCE,
    0xBEE3,
    0xC857,
    0x538B,
    0x253F,
    0xB3A4,
    0xC510,
    0x5ECC,
    0x2878,
    0x7955,
    0x0FE1,
    0x943D,
    0xE289,
    0x3667,
    0x40D3,
    0xDB0F,
    0xADBB,
    0xFC96,
    0x8A22,
    0x11FE,
    0x674A,
    0xA803,
    0xDEB7,
    0x456B,
    0x33DF,
    0x62F2,
    0x1446,
    0x8F9A,
    0xF92E,
    0x2DC0,
    0x5B74,
    0xC0A8,
    0xB61C,
    0xE731,
    0x9185,
    0x0A59,
    0x7CED,
    0x84EA,
    0xF25E,
    0x6982,
    0x1F36,
    0x4E1B,
    0x38AF,
    0xA373,
    0xD5C7,
    0x0129,
    0x779D,
    0xEC41,
    0x9AF5,
    0xCBD8,
    0xBD6C,
    0x26B0,
    0x5004,
    0x9F4D,
    0xE9F9,
    0x7225,
    0x0491,
    0x55BC,
    0x2308,
    0xB8D4,
    0xCE60,
    0x1A8E,
    0x6C3A,
    0xF7E6,
    0x8152,
    0xD07F,
    0xA6CB,
    0x3D17,
    0x4BA3,
};

uint16_t rid_link_crc16(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFF;
    if (data == NULL) {
        return crc;
    }
    size_t i = 0;
    for (; len - i >= 4; i += 4) {
        crc = (uint16_t)(CRC16_TAB3[(crc >> 8) ^ data[i]] ^ CRC16_TAB2[(crc & 0xFF) ^ data[i + 1]] ^
                         CRC16_TAB1[data[i + 2]] ^ CRC16_TAB[data[i + 3]]);
    }
    for (; i < len; i++) {
        crc = (uint16_t)((crc << 8) ^ CRC16_TAB[((crc >> 8) ^ data[i]) & 0xFF]);
    }
    return crc;
}

/* ==========================================================================
 * COBS.
 *
 * The code byte says how far to the next zero. A run of 254 non-zero bytes is
 * the special case: it emits 0xFF and starts a new group WITHOUT consuming a
 * zero from the input, which is the part everyone gets wrong first.
 * ========================================================================== */
/* Where the first zero byte is in p[0..n), or n. A word at a time: a 32-bit
 * word holds a zero byte exactly when (w - 0x01010101) & ~w & 0x80808080 is
 * non-zero, so three operations decide four bytes, and only the word that
 * holds one is looked at bytewise. newlib's memchr was MEASURED at 128 us over
 * a 1514-byte frame on the C6 -- no faster than the byte loop it replaced. */
static size_t zero_at(const uint8_t *p, size_t n)
{
    size_t i = 0;
    while (i < n && ((uintptr_t)(p + i) & 3u) != 0) {
        if (p[i] == 0) {
            return i;
        }
        i++;
    }
    for (; n - i >= 4; i += 4) {
        uint32_t w;
        memcpy(&w, __builtin_assume_aligned(p + i, 4), sizeof w);
        if (((w - 0x01010101u) & ~w & 0x80808080u) != 0) {
            break;
        }
    }
    for (; i < n; i++) {
        if (p[i] == 0) {
            return i;
        }
    }
    return n;
}

size_t rid_link_cobs_encode(const uint8_t *in, size_t len, uint8_t *out, size_t cap)
{
    if (in == NULL || out == NULL || cap == 0) {
        return 0;
    }

    /* A GROUP AT A TIME, NOT A BYTE AT A TIME.
     *
     * A group is a code byte and then the run of non-zero bytes up to the next
     * zero, at most 254 of them -- so it is a search and a copy, and both go
     * a word at a time (zero_at() above, and memcpy). The byte loop this replaces decided
     * every byte on its own and MEASURED 181 us per 1514-byte frame on the C6,
     * the largest single cost of carrying an Ethernet frame over the link.
     *
     * Byte for byte the same output, the paper's vectors included: test/host
     * checks them, and checks this against a reference encoder on random
     * frames of every zero density. */
    size_t read = 0;
    size_t write = 0;
    for (;;) {
        const size_t left = len - read;
        const size_t span = left < 254 ? left : 254;
        const size_t run = zero_at(in + read, span);
        const bool zero = run < span;

        if (run + 1 > cap - write) {
            return 0;
        }
        out[write] = (uint8_t)(run + 1);
        memcpy(out + write + 1, in + read, run);
        write += run + 1;
        read += run;

        if (zero) {
            /* The zero is what the code byte stood for: consume it, and open
             * the next group -- even when it was the last byte, which is how
             * a trailing zero comes out as a final code of 1. */
            read++;
            continue;
        }
        /* A full group with more to come closes WITHOUT consuming anything.
         * `read < len` is the whole subtlety: the reference implementation
         * everyone copies omits it and emits a trailing empty group, so 254
         * non-zero bytes come out as 256 rather than the 255 in the paper's
         * own table (example 6). Both decode, but only one matches the
         * published vectors, and the two chips have to agree with something
         * written down. */
        if (run == 254 && read < len) {
            continue;
        }
        return write;
    }
}

size_t rid_link_cobs_decode(const uint8_t *in, size_t len, uint8_t *out, size_t cap)
{
    if (in == NULL || out == NULL || len == 0) {
        return 0;
    }

    size_t read = 0;
    size_t write = 0;
    while (read < len) {
        const uint8_t code = in[read];
        /* A zero code byte cannot occur in valid COBS: the encoder never emits
         * one. Seeing it means corruption, or a delimiter that leaked into the
         * payload. */
        if (code == 0) {
            return 0;
        }
        /* The run must fit in what is left. Without this check a truncated
         * frame reads off the end of the input — the classic COBS bug, and the
         * one a fuzzer finds in seconds. */
        if (read + code > len) {
            return 0;
        }
        read++;

        for (uint8_t i = 1; i < code; i++) {
            /* Valid COBS output contains no zero ANYWHERE, not just in the code
             * bytes — that is the entire property the delimiter relies on. A
             * zero here is corruption, and decoding it into the payload would
             * hand the caller bytes nobody sent. */
            if (in[read] == 0) {
                return 0;
            }
            if (write >= cap) {
                return 0;
            }
            out[write++] = in[read++];
        }
        /* A group shorter than 0xFF stood for a zero in the original — except
         * at the very end, where there is nothing after it. */
        if (code != 0xFF && read < len) {
            if (write >= cap) {
                return 0;
            }
            out[write++] = 0;
        }
    }
    return write;
}

/* ==========================================================================
 * STATUS
 * ========================================================================== */
static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v);
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

size_t rid_link_status_encode(const rid_link_status_t *st, uint8_t *out, size_t cap)
{
    if (st == NULL || out == NULL || cap < RID_LINK_STATUS_MAX) {
        return 0;
    }
    out[0] = st->chip;
    out[1] = st->mode;
    out[2] = st->bands;
    /* Byte 3 was the reserved one, zeroed so a future field would read as
     * absent. This is that field, and an older image's zero says "no radios
     * declared" — which `per_radio` is what distinguishes from "none up". */
    out[3] = st->radios;
    put_u32(out + 4, st->uptime_s);
    put_u32(out + 8, st->ble_heard);
    put_u32(out + 12, st->ble_dropped);
    put_u32(out + 16, st->wifi_heard);
    put_u32(out + 20, st->wifi_dropped);
    put_u32(out + 24, st->wifi_frames);
    out[28] = st->features;
    return RID_LINK_STATUS_MAX;
}

bool rid_link_status_decode(const uint8_t *in, size_t len, rid_link_status_t *st)
{
    if (in == NULL || st == NULL || len < RID_LINK_STATUS_LEN) {
        return false;
    }
    memset(st, 0, sizeof *st);
    st->chip = in[0];
    st->mode = in[1];
    st->bands = in[2];
    st->uptime_s = get_u32(in + 4);
    st->ble_heard = get_u32(in + 8);
    st->ble_dropped = get_u32(in + 12);

    /* SHORTER IS AN OLDER CO-PROCESSOR, not a broken one. The two chips are
     * flashed separately, so a P4 carrying this build meets a C6 that predates
     * it every time an update is pending — including the update that would fix
     * it. The short form is read for what it does say and `per_radio` records
     * that the rest is absent rather than zero. */
    if (len >= 24) {
        st->radios = in[3];
        st->wifi_heard = get_u32(in + 16);
        st->wifi_dropped = get_u32(in + 20);
        st->per_radio = true;
    }
    if (len >= 28) {
        st->wifi_frames = get_u32(in + 24);
    }
    if (len >= 29) {
        st->features = in[28];
    }

    /* Longer than we know about is FINE and must stay fine: it is a newer
     * co-processor with a field appended, and the version only bumps when a
     * change breaks the fields above. Refusing here would make every additive
     * change a flag-day for two chips flashed separately. */
    return true;
}

/* ==========================================================================
 * Baseband capture
 * ========================================================================== */
uint32_t rid_link_sdr_rate_hz(uint8_t rate)
{
    switch (rate) {
    case RID_LINK_SDR_RATE_80M:
        return 80000000u;
    case RID_LINK_SDR_RATE_40M:
        return 40000000u;
    case RID_LINK_SDR_RATE_16M:
        return 16000000u;
    case RID_LINK_SDR_RATE_20M:
        return 20000000u;
    default:
        return 0;
    }
}

size_t rid_link_sdr_req_encode(const rid_link_sdr_req_t *r, uint8_t *out, size_t cap)
{
    if (r == NULL || out == NULL || cap < RID_LINK_SDR_REQ_LEN) {
        return 0;
    }
    put_u32(out, r->centre_khz);
    out[4] = r->rate;
    out[5] = r->filter;
    out[6] = r->gain;
    out[7] = (uint8_t)r->n;
    out[8] = (uint8_t)(r->n >> 8);
    out[9] = r->flags;
    put_u32(out + 10, r->at);
    return RID_LINK_SDR_REQ_LEN;
}

bool rid_link_sdr_req_decode(const uint8_t *in, size_t len, rid_link_sdr_req_t *r)
{
    if (in == NULL || r == NULL || len < RID_LINK_SDR_REQ_MIN) {
        return false;
    }
    r->centre_khz = get_u32(in);
    r->rate = in[4];
    r->filter = in[5];
    r->gain = in[6];
    r->n = (uint16_t)(in[7] | in[8] << 8);
    r->flags = len >= RID_LINK_SDR_REQ_LEN ? in[9] : 0;
    r->at = len >= RID_LINK_SDR_REQ_LEN ? get_u32(in + 10) : 0;
    if (rid_link_sdr_rate_hz(r->rate) == 0 || r->n == 0 || r->n > RID_LINK_SDR_SAMPLES_LONG) {
        return false;
    }
    return r->filter <= RID_LINK_SDR_FILTER_MAX || r->filter == RID_LINK_SDR_FILTER_CAL;
}

size_t rid_link_sdr_cap_encode(const rid_link_sdr_cap_t *c, uint8_t *out, size_t cap)
{
    if (c == NULL || out == NULL || cap < RID_LINK_SDR_CAP_LEN) {
        return 0;
    }
    put_u32(out, c->lo_khz);
    out[4] = (uint8_t)c->n;
    out[5] = (uint8_t)(c->n >> 8);
    out[6] = c->rate;
    out[7] = c->flags;
    out[8] = c->gain_min;
    out[9] = c->gain_max;
    out[10] = (uint8_t)c->clipped;
    out[11] = (uint8_t)(c->clipped >> 8);
    out[12] = (uint8_t)c->burst_us;
    out[13] = (uint8_t)(c->burst_us >> 8);
    out[14] = c->filter;
    put_u32(out + 15, c->t_trig);
    put_u32(out + 19, c->now);
    return RID_LINK_SDR_CAP_LEN;
}

bool rid_link_sdr_cap_decode(const uint8_t *in, size_t len, rid_link_sdr_cap_t *c)
{
    if (in == NULL || c == NULL || len < RID_LINK_SDR_CAP_MIN) {
        return false;
    }
    c->lo_khz = get_u32(in);
    c->n = (uint16_t)(in[4] | in[5] << 8);
    c->rate = in[6];
    c->flags = in[7];
    c->gain_min = in[8];
    c->gain_max = in[9];
    c->clipped = (uint16_t)(in[10] | in[11] << 8);
    c->burst_us = (uint16_t)(in[12] | in[13] << 8);
    c->filter = in[14];
    c->t_trig = len >= RID_LINK_SDR_CAP_LEN ? get_u32(in + 15) : 0;
    c->now = len >= RID_LINK_SDR_CAP_LEN ? get_u32(in + 19) : 0;
    return c->n <= RID_LINK_SDR_SAMPLES_LONG;
}

size_t rid_link_sdr_packed_len(size_t samples)
{
    return samples / 2 * 5 + (samples & 1) * 3;
}

static uint32_t sdr_field(int16_t v)
{
    if (v < -512) {
        v = -512;
    } else if (v > 511) {
        v = 511;
    }
    return (uint32_t)v & 0x3FFu;
}

static int16_t sdr_signed(uint32_t f)
{
    return (int16_t)((int32_t)(f & 0x3FFu) - (int32_t)((f & 0x200u) << 1));
}

size_t rid_link_sdr_pack(const int16_t *iq, size_t samples, uint8_t *out, size_t cap)
{
    const size_t need = rid_link_sdr_packed_len(samples);
    if (iq == NULL || out == NULL || cap < need) {
        return 0;
    }
    size_t o = 0;
    for (size_t s = 0; s < samples; s += 2) {
        /* Forty bits for a pair, twenty for a lone last sample. */
        uint64_t bits = sdr_field(iq[2 * s]) | sdr_field(iq[2 * s + 1]) << 10;
        size_t bytes = 3;
        if (s + 1 < samples) {
            bits |= (uint64_t)sdr_field(iq[2 * s + 2]) << 20 | (uint64_t)sdr_field(iq[2 * s + 3]) << 30;
            bytes = 5;
        }
        for (size_t b = 0; b < bytes; b++) {
            out[o++] = (uint8_t)(bits >> (8 * b));
        }
    }
    return o;
}

size_t rid_link_sdr_unpack(const uint8_t *in, size_t len, int16_t *iq, size_t max_samples)
{
    if (in == NULL || iq == NULL) {
        return 0;
    }
    size_t s = 0;
    size_t i = 0;
    while (s < max_samples && i + 3 <= len) {
        const size_t bytes = (i + 5 <= len) ? 5 : 3;
        uint64_t bits = 0;
        for (size_t b = 0; b < bytes; b++) {
            bits |= (uint64_t)in[i + b] << (8 * b);
        }
        i += bytes;
        iq[2 * s] = sdr_signed((uint32_t)bits);
        iq[2 * s + 1] = sdr_signed((uint32_t)(bits >> 10));
        s++;
        if (bytes == 5 && s < max_samples) {
            iq[2 * s] = sdr_signed((uint32_t)(bits >> 20));
            iq[2 * s + 1] = sdr_signed((uint32_t)(bits >> 30));
            s++;
        }
    }
    return s;
}

/* ==========================================================================
 * Frames
 * ========================================================================== */
size_t rid_link_frame(uint8_t type, uint8_t seq, const uint8_t *body, size_t body_len, uint8_t *out,
    size_t cap, uint8_t *scratch, size_t scratch_cap)
{
    if (out == NULL || scratch == NULL) {
        return 0;
    }
    if (body_len > 0 && body == NULL) {
        return 0;
    }
    if (body_len > RID_LINK_PAYLOAD_MAX - RID_LINK_HDR_LEN - 2) {
        return 0;
    }
    if (scratch_cap < RID_LINK_HDR_LEN + body_len + 2) {
        return 0;
    }

    uint8_t *raw = scratch;
    raw[0] = RID_LINK_VERSION;
    raw[1] = type;
    raw[2] = seq;
    raw[3] = (uint8_t)(body_len >> 8);
    raw[4] = (uint8_t)body_len;
    if (body_len) {
        memcpy(raw + RID_LINK_HDR_LEN, body, body_len);
    }

    /* The CRC covers the header too. Covering only the body would let a
     * corrupted length through, and the length is what says where the body
     * ends. */
    const size_t n = RID_LINK_HDR_LEN + body_len;
    const uint16_t crc = rid_link_crc16(raw, n);
    raw[n] = (uint8_t)(crc >> 8);
    raw[n + 1] = (uint8_t)(crc & 0xFF);

    const size_t enc = rid_link_cobs_encode(raw, n + 2, out, cap ? cap - 1 : 0);
    if (enc == 0) {
        return 0;
    }
    out[enc] = 0x00;              /* the delimiter COBS guarantees is unique */
    return enc + 1;
}

/* ==========================================================================
 * Receiving
 * ========================================================================== */
void rid_link_rx_init(rid_link_rx_t *rx)
{
    if (rx != NULL) {
        memset(rx, 0, sizeof *rx);
    }
}

/* Everything that happens when a delimiter arrives, which is the whole of the
 * decoding. Split out so the byte-at-a-time and block-at-a-time entry points
 * below cannot drift apart: they differ only in how they get here. */
static bool rx_delimit(rid_link_rx_t *rx, rid_link_hdr_t *hdr, uint8_t *body)
{
    /* A delimiter: whatever we have is a candidate frame. */
    const size_t n = rx->n;
    const bool over = rx->overrun;
    rx->n = 0;
    rx->overrun = false;

    if (over) {
        rx->overruns++;
        return false;
    }
    if (n == 0) {
        return false;      /* back-to-back delimiters, or idle line */
    }

    uint8_t raw[RID_LINK_FRAME_MAX];
    const size_t dec = rid_link_cobs_decode(rx->buf, n, raw, sizeof raw);
    if (dec < RID_LINK_HDR_LEN_V1 + 2) {
        rx->bad_cobs++;
        return false;
    }

    const size_t payload = dec - 2;
    const uint16_t want = (uint16_t)((uint16_t)raw[payload] << 8 | raw[payload + 1]);
    if (rid_link_crc16(raw, payload) != want) {
        rx->bad_crc++;
        return false;
    }

    /* Version before fields, because the versions differ in where the fields
     * ARE. Both are read -- see RID_LINK_VERSION for why refusing version 1
     * would be a way to strand a co-processor rather than a safety check. */
    size_t hdr_len;
    uint16_t len;
    if (raw[0] == RID_LINK_VERSION) {
        hdr_len = RID_LINK_HDR_LEN;
        len = (uint16_t)((uint16_t)raw[3] << 8 | raw[4]);
    } else if (raw[0] == RID_LINK_VERSION_V1) {
        hdr_len = RID_LINK_HDR_LEN_V1;
        len = raw[3];
    } else {
        rx->bad_ver++;
        return false;
    }
    if (payload < hdr_len) {
        rx->bad_cobs++;
        return false;
    }

    /* The declared length has to match what actually arrived. The CRC already
     * makes disagreement improbable, but "improbable" is not the same as
     * "cannot", and this is the field that decides how many bytes get copied. */
    if ((size_t)len + hdr_len != payload) {
        rx->bad_cobs++;
        return false;
    }

    hdr->version = raw[0];
    hdr->type = raw[1];
    hdr->seq = raw[2];
    hdr->len = len;
    if (len) {
        memcpy(body, raw + hdr_len, len);
    }
    rx->frames++;
    return true;
}

bool rid_link_rx_byte(rid_link_rx_t *rx, uint8_t byte, rid_link_hdr_t *hdr, uint8_t *body)
{
    if (rx == NULL || hdr == NULL || body == NULL) {
        return false;
    }

    if (byte != 0x00) {
        if (rx->n < sizeof rx->buf) {
            rx->buf[rx->n++] = byte;
        } else {
            /* Remember it rather than resetting here. Resetting mid-frame would
             * treat the REST of an over-long frame as the start of a new one,
             * and then its delimiter would end a frame nobody sent. */
            rx->overrun = true;
        }
        return false;
    }
    return rx_delimit(rx, hdr, body);
}

size_t rid_link_rx_block(
    rid_link_rx_t *rx, const uint8_t *in, size_t len, rid_link_hdr_t *hdr, uint8_t *body, bool *got)
{
    /* A CALL PER BYTE WAS THE MOST EXPENSIVE THING LEFT ON THIS LINK.
     *
     * rid_link_rx_byte() is the honest description of the state machine and it
     * stays. But it lives in a different translation unit from every caller, so
     * feeding it a 6 KB read meant six thousand un-inlinable calls, each one
     * re-checking three pointers for NULL to append a single byte.
     *
     * MEASURED, before this existed: 267 us to parse one 1540-byte frame on the
     * P4, of which the COBS pass and the CRC pass together were about 50. The
     * other 216 us was the calling.
     *
     * This does the identical thing with memchr and memcpy -- find the next
     * delimiter, take the run before it in one go -- and then hands the
     * delimiter to exactly the same code. The state machine is not duplicated;
     * see rx_delimit() above. */
    if (got) {
        *got = false;
    }
    if (rx == NULL || in == NULL || hdr == NULL || body == NULL || len == 0) {
        return len;
    }

    const uint8_t *zero = memchr(in, 0x00, len);
    const size_t run = zero ? (size_t)(zero - in) : len;

    if (run) {
        const size_t space = sizeof rx->buf - rx->n;
        const size_t take = run < space ? run : space;
        if (take) {
            memcpy(rx->buf + rx->n, in, take);
            rx->n += take;
        }
        /* Same rule as the byte-at-a-time path: remember the overflow rather
         * than resetting, so the rest of an over-long frame is not mistaken for
         * the start of the next one. */
        if (take < run) {
            rx->overrun = true;
        }
    }

    if (!zero) {
        return len;
    }

    const bool frame = rx_delimit(rx, hdr, body);
    if (got) {
        *got = frame;
    }
    return run + 1;                    /* the delimiter is consumed too */
}

/* --- the management peripheral ------------------------------------------ */

size_t rid_link_periph_encode(const rid_link_periph_t *p, uint8_t *out, size_t cap)
{
    if (p == NULL || out == NULL) {
        return 0;
    }
    const size_t name = strnlen(p->name, RID_LINK_PERIPH_NAME_MAX);
    if (cap < RID_LINK_PERIPH_HDR + name) {
        return 0;
    }
    out[0] = p->state;
    out[1] = p->why;
    out[2] = p->addr_type;
    memcpy(out + 3, p->addr, 6);
    out[9] = p->bonded;
    for (int i = 0; i < 4; i++) {
        out[10 + i] = (uint8_t)(p->passkey >> (8 * i));
    }
    out[14] = (uint8_t)p->mtu;
    out[15] = (uint8_t)(p->mtu >> 8);
    memcpy(out + RID_LINK_PERIPH_HDR, p->name, name);
    return RID_LINK_PERIPH_HDR + name;
}

bool rid_link_periph_decode(const uint8_t *in, size_t len, rid_link_periph_t *p)
{
    if (in == NULL || p == NULL || len < RID_LINK_PERIPH_HDR || len > RID_LINK_PERIPH_HDR + RID_LINK_PERIPH_NAME_MAX) {
        return false;
    }
    memset(p, 0, sizeof *p);
    p->state = in[0];
    p->why = in[1];
    p->addr_type = in[2];
    memcpy(p->addr, in + 3, 6);
    p->bonded = in[9];
    p->passkey = (uint32_t)in[10] | (uint32_t)in[11] << 8 | (uint32_t)in[12] << 16 | (uint32_t)in[13] << 24;
    p->mtu = (uint16_t)(in[14] | in[15] << 8);
    memcpy(p->name, in + RID_LINK_PERIPH_HDR, len - RID_LINK_PERIPH_HDR);
    return true;
}

size_t rid_link_bonds_encode(const rid_link_bond_t *b, size_t n, uint8_t *out, size_t cap)
{
    if (out == NULL || n > RID_LINK_BOND_MAX || cap < 1 + 7 * n || (n && b == NULL)) {
        return 0;
    }
    out[0] = (uint8_t)n;
    for (size_t i = 0; i < n; i++) {
        out[1 + 7 * i] = b[i].type;
        memcpy(out + 2 + 7 * i, b[i].addr, 6);
    }
    return 1 + 7 * n;
}

int rid_link_bonds_decode(const uint8_t *in, size_t len, rid_link_bond_t *out, size_t cap)
{
    if (in == NULL || len < 1 || in[0] > RID_LINK_BOND_MAX || len != 1 + 7 * (size_t)in[0] || in[0] > cap) {
        return -1;
    }
    for (size_t i = 0; i < in[0]; i++) {
        out[i].type = in[1 + 7 * i];
        memcpy(out[i].addr, in + 2 + 7 * i, 6);
    }
    return in[0];
}
