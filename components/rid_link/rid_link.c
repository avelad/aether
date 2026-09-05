#include "rid_link.h"

#include <string.h>

/* ==========================================================================
 * CRC-16/CCITT-FALSE.
 *
 * THIS USED TO SAY BITWISE WAS THE RIGHT TRADE, AND IT WROTE DOWN THE CONDITION
 * UNDER WHICH IT WOULD NOT BE: "a 512-byte table to save microseconds on a
 * 250-byte frame that arrives a few times a second is the wrong trade on a chip
 * where RAM is the scarce thing. If profiling ever disagrees, the table version
 * must reproduce these test vectors exactly."
 *
 * Profiling disagreed. The frame is 1.5 KB now, not 250 bytes, and it arrives
 * hundreds of times a second rather than a few -- so the premise expired
 * without the note noticing. It does reproduce the vectors; see the table
 * itself, further down, for what was measured.
 * ========================================================================== */
size_t rid_link_ble_obs_encode(const rid_link_ble_obs_t *o, uint8_t *out, size_t cap)
{
    if (o == NULL || out == NULL) return 0;
    if (o->adv_len > RID_LINK_BLE_ADV_MAX) return 0;
    const size_t n = RID_LINK_BLE_OBS_HDR + o->adv_len;
    if (cap < n) return 0;

    memcpy(out, o->addr, 6);
    out[6] = o->addr_type;
    out[7] = (uint8_t)o->rssi;
    out[8] = o->flags;
    out[9] = o->adv_len;
    if (o->adv_len) memcpy(out + RID_LINK_BLE_OBS_HDR, o->adv, o->adv_len);
    return n;
}

bool rid_link_ble_obs_decode(const uint8_t *in, size_t len, rid_link_ble_obs_t *o)
{
    if (in == NULL || o == NULL || len < RID_LINK_BLE_OBS_HDR) return false;

    const uint8_t adv_len = in[9];
    /* THE LENGTH BYTE IS NOT EVIDENCE. It came off the wire; the frame it
     * arrived in is what says how many bytes there really are. A record
     * claiming more than it carries is refused rather than read past. */
    if (adv_len > RID_LINK_BLE_ADV_MAX) return false;
    if (len < (size_t)RID_LINK_BLE_OBS_HDR + adv_len) return false;

    memset(o, 0, sizeof *o);
    memcpy(o->addr, in, 6);
    o->addr_type = in[6];
    o->rssi      = (int8_t)in[7];
    o->flags     = in[8];
    o->adv_len   = adv_len;
    if (adv_len) memcpy(o->adv, in + RID_LINK_BLE_OBS_HDR, adv_len);
    return true;
}

size_t rid_link_wifi_obs_encode(const rid_link_wifi_obs_t *o, uint8_t *out, size_t cap)
{
    if (o == NULL || out == NULL) return 0;
    if (o->ssid_len > RID_LINK_SSID_MAX) return 0;
    const size_t n = RID_LINK_WIFI_OBS_HDR + o->ssid_len;
    if (cap < n) return 0;

    memcpy(out, o->bssid, 6);
    out[6]  = (uint8_t)o->rssi;
    out[7]  = o->channel;
    out[8]  = o->band;
    out[9]  = o->auth;
    out[10] = o->phy;
    out[11] = o->sec;
    out[12] = (uint8_t)(o->width_mhz & 0xFF);
    out[13] = (uint8_t)(o->width_mhz >> 8);
    out[14] = o->hidden ? 1 : 0;
    out[15] = o->ssid_len;
    if (o->ssid_len) memcpy(out + RID_LINK_WIFI_OBS_HDR, o->ssid, o->ssid_len);
    return n;
}

bool rid_link_wifi_obs_decode(const uint8_t *in, size_t len, rid_link_wifi_obs_t *o)
{
    if (in == NULL || o == NULL || len < RID_LINK_WIFI_OBS_HDR) return false;

    const uint8_t ssid_len = in[15];
    /* The length byte came off the wire; the frame is what says how much there
     * really is. A record claiming more than it carries is refused. */
    if (ssid_len > RID_LINK_SSID_MAX) return false;
    if (len < (size_t)RID_LINK_WIFI_OBS_HDR + ssid_len) return false;

    memset(o, 0, sizeof *o);
    memcpy(o->bssid, in, 6);
    o->rssi      = (int8_t)in[6];
    o->channel   = in[7];
    o->band      = in[8];
    o->auth      = in[9];
    o->phy       = in[10];
    o->sec       = in[11];
    o->width_mhz = (uint16_t)(in[12] | ((uint16_t)in[13] << 8));
    o->hidden    = in[14] != 0;
    o->ssid_len  = ssid_len;
    if (ssid_len) memcpy(o->ssid, in + RID_LINK_WIFI_OBS_HDR, ssid_len);
    return true;
}

size_t rid_link_odid_encode(const rid_link_odid_t *o, uint8_t *out, size_t cap)
{
    if (o == NULL || out == NULL) return 0;
    if (o->len > RID_LINK_ODID_MAX) return 0;
    const size_t n = RID_LINK_ODID_HDR + o->len;
    if (cap < n) return 0;

    memcpy(out, o->addr, 6);
    out[6] = (uint8_t)o->rssi;
    out[7] = o->tech;
    out[8] = o->channel;
    out[9] = o->len;
    if (o->len) memcpy(out + RID_LINK_ODID_HDR, o->data, o->len);
    return n;
}

bool rid_link_odid_decode(const uint8_t *in, size_t len, rid_link_odid_t *o)
{
    if (in == NULL || o == NULL || len < RID_LINK_ODID_HDR) return false;

    const uint8_t n = in[9];
    if (n > RID_LINK_ODID_MAX) return false;
    if (len < (size_t)RID_LINK_ODID_HDR + n) return false;

    memset(o, 0, sizeof *o);
    memcpy(o->addr, in, 6);
    o->rssi    = (int8_t)in[6];
    o->tech    = in[7];
    o->channel = in[8];
    o->len     = n;
    if (n) memcpy(o->data, in + RID_LINK_ODID_HDR, n);
    return true;
}

size_t rid_link_sta_encode(const rid_link_sta_t *st, uint8_t *out, size_t cap)
{
    if (st == NULL || out == NULL) return 0;
    uint8_t n = st->ssid_len;
    if (n > sizeof st->ssid - 1) n = (uint8_t)(sizeof st->ssid - 1);
    if (cap < (size_t)RID_LINK_STA_HDR + n) return 0;

    out[0] = st->state;
    out[1] = st->reason;
    memcpy(out + 2, st->mac, 6);
    out[8] = (uint8_t)st->rssi;
    out[9] = st->phy;
    out[10] = st->channel;
    if (n) memcpy(out + RID_LINK_STA_HDR, st->ssid, n);
    return (size_t)RID_LINK_STA_HDR + n;
}

bool rid_link_sta_decode(const uint8_t *in, size_t len, rid_link_sta_t *st)
{
    if (in == NULL || st == NULL || len < RID_LINK_STA_HDR) return false;

    /* The SSID is whatever is left, and 32 octets is all it may be. A record
     * claiming more than the frame carries is refused rather than read past --
     * the same rule as every other body here, and it matters more for this one
     * because an SSID is 32 bytes chosen by a stranger. */
    size_t n = len - RID_LINK_STA_HDR;
    if (n > sizeof st->ssid - 1) return false;

    memset(st, 0, sizeof *st);
    st->state  = in[0];
    st->reason = in[1];
    memcpy(st->mac, in + 2, 6);
    st->rssi    = (int8_t)in[8];
    st->phy     = in[9];
    st->channel = in[10];
    st->ssid_len = (uint8_t)n;
    if (n) memcpy(st->ssid, in + RID_LINK_STA_HDR, n);
    st->ssid[n] = '\0';
    return true;
}

size_t rid_link_gatt_encode(const rid_link_gatt_t *g, uint8_t *out, size_t cap)
{
    if (g == NULL || out == NULL) return 0;
    if (g->len > RID_LINK_GATT_TEXT_MAX) return 0;
    const size_t n = RID_LINK_GATT_HDR + g->len;
    if (cap < n) return 0;

    out[0] = g->seq;
    out[1] = g->kind;
    out[2] = g->a;
    out[3] = g->b;
    out[4] = g->props;
    out[5] = g->len;
    if (g->len) memcpy(out + RID_LINK_GATT_HDR, g->text, g->len);
    return n;
}

bool rid_link_gatt_decode(const uint8_t *in, size_t len, rid_link_gatt_t *g)
{
    if (in == NULL || g == NULL || len < RID_LINK_GATT_HDR) return false;

    const uint8_t tlen = in[5];
    /* The length byte came off the wire; the frame is what says how much there
     * really is. A record claiming more than it carries is refused, like every
     * other body in this protocol. */
    if (tlen > RID_LINK_GATT_TEXT_MAX) return false;
    if (len < (size_t)RID_LINK_GATT_HDR + tlen) return false;

    memset(g, 0, sizeof *g);
    g->seq   = in[0];
    g->kind  = in[1];
    g->a     = in[2];
    g->b     = in[3];
    g->props = in[4];
    g->len   = tlen;
    if (tlen) memcpy(g->text, in + RID_LINK_GATT_HDR, tlen);
    return true;
}

/* A TABLE, BECAUSE THIS TURNED OUT TO BE THE SLOWEST THING ON THE LINK.
 *
 * This was the textbook bit-by-bit form -- eight shift-and-xor rounds per byte
 * -- which is fine for the 20-byte frames it was written for and is not fine
 * for the 1.5 KB ones this link carries now. Twelve thousand inner iterations
 * per frame, on BOTH chips, once to send and once to receive.
 *
 * MEASURED with the link test, before this change: the P4 spent 781 ms of a
 * 2012 ms window in COBS-plus-CRC -- 39 per cent of the whole measurement --
 * and the C6 managed only 1082 frames in the same window. The bus was never
 * the limit; this was.
 *
 * Same polynomial (CCITT, 0x1021, MSB first) and the same 0xFFFF seed, so every
 * frame either firmware has ever produced still checks. The table is derived
 * from the routine it replaces and was verified against it on 1200 random
 * vectors before this was written, and test/host covers it besides.
 *
 * 512 bytes of rodata for roughly a tenfold reduction: one lookup and one xor
 * per byte instead of eight conditional shifts. */
static const uint16_t CRC16_TAB[256] = {
    0x0000, 0x1021, 0x2042, 0x3063, 0x4084, 0x50A5, 0x60C6, 0x70E7,
    0x8108, 0x9129, 0xA14A, 0xB16B, 0xC18C, 0xD1AD, 0xE1CE, 0xF1EF,
    0x1231, 0x0210, 0x3273, 0x2252, 0x52B5, 0x4294, 0x72F7, 0x62D6,
    0x9339, 0x8318, 0xB37B, 0xA35A, 0xD3BD, 0xC39C, 0xF3FF, 0xE3DE,
    0x2462, 0x3443, 0x0420, 0x1401, 0x64E6, 0x74C7, 0x44A4, 0x5485,
    0xA56A, 0xB54B, 0x8528, 0x9509, 0xE5EE, 0xF5CF, 0xC5AC, 0xD58D,
    0x3653, 0x2672, 0x1611, 0x0630, 0x76D7, 0x66F6, 0x5695, 0x46B4,
    0xB75B, 0xA77A, 0x9719, 0x8738, 0xF7DF, 0xE7FE, 0xD79D, 0xC7BC,
    0x48C4, 0x58E5, 0x6886, 0x78A7, 0x0840, 0x1861, 0x2802, 0x3823,
    0xC9CC, 0xD9ED, 0xE98E, 0xF9AF, 0x8948, 0x9969, 0xA90A, 0xB92B,
    0x5AF5, 0x4AD4, 0x7AB7, 0x6A96, 0x1A71, 0x0A50, 0x3A33, 0x2A12,
    0xDBFD, 0xCBDC, 0xFBBF, 0xEB9E, 0x9B79, 0x8B58, 0xBB3B, 0xAB1A,
    0x6CA6, 0x7C87, 0x4CE4, 0x5CC5, 0x2C22, 0x3C03, 0x0C60, 0x1C41,
    0xEDAE, 0xFD8F, 0xCDEC, 0xDDCD, 0xAD2A, 0xBD0B, 0x8D68, 0x9D49,
    0x7E97, 0x6EB6, 0x5ED5, 0x4EF4, 0x3E13, 0x2E32, 0x1E51, 0x0E70,
    0xFF9F, 0xEFBE, 0xDFDD, 0xCFFC, 0xBF1B, 0xAF3A, 0x9F59, 0x8F78,
    0x9188, 0x81A9, 0xB1CA, 0xA1EB, 0xD10C, 0xC12D, 0xF14E, 0xE16F,
    0x1080, 0x00A1, 0x30C2, 0x20E3, 0x5004, 0x4025, 0x7046, 0x6067,
    0x83B9, 0x9398, 0xA3FB, 0xB3DA, 0xC33D, 0xD31C, 0xE37F, 0xF35E,
    0x02B1, 0x1290, 0x22F3, 0x32D2, 0x4235, 0x5214, 0x6277, 0x7256,
    0xB5EA, 0xA5CB, 0x95A8, 0x8589, 0xF56E, 0xE54F, 0xD52C, 0xC50D,
    0x34E2, 0x24C3, 0x14A0, 0x0481, 0x7466, 0x6447, 0x5424, 0x4405,
    0xA7DB, 0xB7FA, 0x8799, 0x97B8, 0xE75F, 0xF77E, 0xC71D, 0xD73C,
    0x26D3, 0x36F2, 0x0691, 0x16B0, 0x6657, 0x7676, 0x4615, 0x5634,
    0xD94C, 0xC96D, 0xF90E, 0xE92F, 0x99C8, 0x89E9, 0xB98A, 0xA9AB,
    0x5844, 0x4865, 0x7806, 0x6827, 0x18C0, 0x08E1, 0x3882, 0x28A3,
    0xCB7D, 0xDB5C, 0xEB3F, 0xFB1E, 0x8BF9, 0x9BD8, 0xABBB, 0xBB9A,
    0x4A75, 0x5A54, 0x6A37, 0x7A16, 0x0AF1, 0x1AD0, 0x2AB3, 0x3A92,
    0xFD2E, 0xED0F, 0xDD6C, 0xCD4D, 0xBDAA, 0xAD8B, 0x9DE8, 0x8DC9,
    0x7C26, 0x6C07, 0x5C64, 0x4C45, 0x3CA2, 0x2C83, 0x1CE0, 0x0CC1,
    0xEF1F, 0xFF3E, 0xCF5D, 0xDF7C, 0xAF9B, 0xBFBA, 0x8FD9, 0x9FF8,
    0x6E17, 0x7E36, 0x4E55, 0x5E74, 0x2E93, 0x3EB2, 0x0ED1, 0x1EF0,
};

uint16_t rid_link_crc16(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFF;
    if (data == NULL) return crc;
    for (size_t i = 0; i < len; i++)
        crc = (uint16_t)((crc << 8) ^ CRC16_TAB[((crc >> 8) ^ data[i]) & 0xFF]);
    return crc;
}

/* ==========================================================================
 * COBS.
 *
 * The code byte says how far to the next zero. A run of 254 non-zero bytes is
 * the special case: it emits 0xFF and starts a new group WITHOUT consuming a
 * zero from the input, which is the part everyone gets wrong first.
 * ========================================================================== */
size_t rid_link_cobs_encode(const uint8_t *in, size_t len, uint8_t *out, size_t cap)
{
    if (in == NULL || out == NULL || cap == 0) return 0;

    size_t  read = 0, write = 1;   /* write starts at 1: [0] is the first code */
    size_t  code_at = 0;
    uint8_t code = 1;

    while (read < len) {
        if (in[read] == 0) {
            if (code_at >= cap) return 0;
            out[code_at] = code;
            code_at = write++;
            code = 1;
            read++;
        } else {
            if (write >= cap) return 0;
            out[write++] = in[read++];
            code++;
            if (code == 0xFF && read < len) {
                /* Group full and there is more to come: close it and open
                 * another, without eating an input byte.
                 *
                 * `read < len` is the whole subtlety. The reference
                 * implementation everyone copies omits it and emits a trailing
                 * empty group, so 254 non-zero bytes come out as 256 rather
                 * than the 255 in the paper's own table (example 6). Both
                 * decode, but only one matches the published vectors, and the
                 * two chips have to agree with something written down. */
                if (code_at >= cap) return 0;
                out[code_at] = code;
                code_at = write++;
                code = 1;
            }
        }
    }
    if (code_at >= cap) return 0;
    out[code_at] = code;
    return write;
}

size_t rid_link_cobs_decode(const uint8_t *in, size_t len, uint8_t *out, size_t cap)
{
    if (in == NULL || out == NULL || len == 0) return 0;

    size_t read = 0, write = 0;
    while (read < len) {
        const uint8_t code = in[read];
        /* A zero code byte cannot occur in valid COBS: the encoder never emits
         * one. Seeing it means corruption, or a delimiter that leaked into the
         * payload. */
        if (code == 0) return 0;
        /* The run must fit in what is left. Without this check a truncated
         * frame reads off the end of the input — the classic COBS bug, and the
         * one a fuzzer finds in seconds. */
        if (read + code > len) return 0;
        read++;

        for (uint8_t i = 1; i < code; i++) {
            /* Valid COBS output contains no zero ANYWHERE, not just in the code
             * bytes — that is the entire property the delimiter relies on. A
             * zero here is corruption, and decoding it into the payload would
             * hand the caller bytes nobody sent. */
            if (in[read] == 0) return 0;
            if (write >= cap) return 0;
            out[write++] = in[read++];
        }
        /* A group shorter than 0xFF stood for a zero in the original — except
         * at the very end, where there is nothing after it. */
        if (code != 0xFF && read < len) {
            if (write >= cap) return 0;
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
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
           (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

size_t rid_link_status_encode(const rid_link_status_t *st, uint8_t *out, size_t cap)
{
    if (st == NULL || out == NULL || cap < RID_LINK_STATUS_MAX) return 0;
    out[0] = st->chip;
    out[1] = st->mode;
    out[2] = st->bands;
    /* Byte 3 was the reserved one, zeroed so a future field would read as
     * absent. This is that field, and an older image's zero says "no radios
     * declared" — which `per_radio` is what distinguishes from "none up". */
    out[3] = st->radios;
    put_u32(out + 4,  st->uptime_s);
    put_u32(out + 8,  st->ble_heard);
    put_u32(out + 12, st->ble_dropped);
    put_u32(out + 16, st->wifi_heard);
    put_u32(out + 20, st->wifi_dropped);
    put_u32(out + 24, st->wifi_frames);
    return RID_LINK_STATUS_MAX;
}

bool rid_link_status_decode(const uint8_t *in, size_t len, rid_link_status_t *st)
{
    if (in == NULL || st == NULL || len < RID_LINK_STATUS_LEN) return false;
    memset(st, 0, sizeof *st);
    st->chip        = in[0];
    st->mode        = in[1];
    st->bands       = in[2];
    st->uptime_s    = get_u32(in + 4);
    st->ble_heard   = get_u32(in + 8);
    st->ble_dropped = get_u32(in + 12);

    /* SHORTER IS AN OLDER CO-PROCESSOR, not a broken one. The two chips are
     * flashed separately, so a P4 carrying this build meets a C6 that predates
     * it every time an update is pending — including the update that would fix
     * it. The short form is read for what it does say and `per_radio` records
     * that the rest is absent rather than zero. */
    if (len >= 24) {
        st->radios       = in[3];
        st->wifi_heard   = get_u32(in + 16);
        st->wifi_dropped = get_u32(in + 20);
        st->per_radio    = true;
    }
    if (len >= RID_LINK_STATUS_MAX) st->wifi_frames = get_u32(in + 24);

    /* Longer than we know about is FINE and must stay fine: it is a newer
     * co-processor with a field appended, and the version only bumps when a
     * change breaks the fields above. Refusing here would make every additive
     * change a flag-day for two chips flashed separately. */
    return true;
}

/* ==========================================================================
 * Frames
 * ========================================================================== */
size_t rid_link_frame(uint8_t type, uint8_t seq, const uint8_t *body, size_t body_len,
                      uint8_t *out, size_t cap, uint8_t *scratch, size_t scratch_cap)
{
    if (out == NULL || scratch == NULL) return 0;
    if (body_len > 0 && body == NULL) return 0;
    if (body_len > RID_LINK_PAYLOAD_MAX - RID_LINK_HDR_LEN - 2) return 0;
    if (scratch_cap < RID_LINK_HDR_LEN + body_len + 2) return 0;

    uint8_t *raw = scratch;
    raw[0] = RID_LINK_VERSION;
    raw[1] = type;
    raw[2] = seq;
    raw[3] = (uint8_t)(body_len >> 8);
    raw[4] = (uint8_t)body_len;
    if (body_len) memcpy(raw + RID_LINK_HDR_LEN, body, body_len);

    /* The CRC covers the header too. Covering only the body would let a
     * corrupted length through, and the length is what says where the body
     * ends. */
    const size_t n = RID_LINK_HDR_LEN + body_len;
    const uint16_t crc = rid_link_crc16(raw, n);
    raw[n]     = (uint8_t)(crc >> 8);
    raw[n + 1] = (uint8_t)(crc & 0xFF);

    const size_t enc = rid_link_cobs_encode(raw, n + 2, out, cap ? cap - 1 : 0);
    if (enc == 0) return 0;
    out[enc] = 0x00;              /* the delimiter COBS guarantees is unique */
    return enc + 1;
}

/* ==========================================================================
 * Receiving
 * ========================================================================== */
void rid_link_rx_init(rid_link_rx_t *rx)
{
    if (rx != NULL) memset(rx, 0, sizeof *rx);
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

    if (over)  { rx->overruns++; return false; }
    if (n == 0) return false;      /* back-to-back delimiters, or idle line */

    uint8_t raw[RID_LINK_FRAME_MAX];
    const size_t dec = rid_link_cobs_decode(rx->buf, n, raw, sizeof raw);
    if (dec < RID_LINK_HDR_LEN_V1 + 2) { rx->bad_cobs++; return false; }

    const size_t payload = dec - 2;
    const uint16_t want = (uint16_t)((uint16_t)raw[payload] << 8 | raw[payload + 1]);
    if (rid_link_crc16(raw, payload) != want) { rx->bad_crc++; return false; }

    /* Version before fields, because the versions differ in where the fields
     * ARE. Both are read -- see RID_LINK_VERSION for why refusing the old one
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
    if (payload < hdr_len) { rx->bad_cobs++; return false; }

    /* The declared length has to match what actually arrived. The CRC already
     * makes disagreement improbable, but "improbable" is not the same as
     * "cannot", and this is the field that decides how many bytes get copied. */
    if ((size_t)len + hdr_len != payload) { rx->bad_cobs++; return false; }

    hdr->version = raw[0];
    hdr->type    = raw[1];
    hdr->seq     = raw[2];
    hdr->len     = len;
    if (len) memcpy(body, raw + hdr_len, len);
    rx->frames++;
    return true;
}

bool rid_link_rx_byte(rid_link_rx_t *rx, uint8_t byte,
                      rid_link_hdr_t *hdr, uint8_t *body)
{
    if (rx == NULL || hdr == NULL || body == NULL) return false;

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

size_t rid_link_rx_block(rid_link_rx_t *rx, const uint8_t *in, size_t len,
                         rid_link_hdr_t *hdr, uint8_t *body, bool *got)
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
    if (got) *got = false;
    if (rx == NULL || in == NULL || hdr == NULL || body == NULL || len == 0) return len;

    const uint8_t *zero = memchr(in, 0x00, len);
    const size_t run = zero ? (size_t)(zero - in) : len;

    if (run) {
        const size_t space = sizeof rx->buf - rx->n;
        const size_t take = run < space ? run : space;
        if (take) { memcpy(rx->buf + rx->n, in, take); rx->n += take; }
        /* Same rule as the byte-at-a-time path: remember the overflow rather
         * than resetting, so the rest of an over-long frame is not mistaken for
         * the start of the next one. */
        if (take < run) rx->overrun = true;
    }

    if (!zero) return len;

    const bool frame = rx_delimit(rx, hdr, body);
    if (got) *got = frame;
    return run + 1;                    /* the delimiter is consumed too */
}
