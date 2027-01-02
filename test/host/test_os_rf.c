/*
 * os_rf's ring, its request checks and its wM-Bus decoder. The ring against
 * a model queue, entry by entry, across many wraps; the checks against
 * hand-written expectations for each chip's caps (board_radio_calc.c); the
 * decoder against frames put on the wire by other code: the CRC is checked
 * first against its catalogue value, the 3-of-6 coder is rtl-wmbus's
 * (mode_t_util.h) and the block layouts are its cook_pkt()s'. The IQ checks
 * against ESPECTRO §10.2's table of views and rid_link.h's codes. PULSES'
 * bursts against a Nexus-TH frame laid out from rtl_433's nexus.c (a 500 us
 * pulse, then 1000 us for a 0 and 2000 us for a 1, a 4000 us sync gap), and
 * the squelch, the floor's climb and the joins against hand-worked runs.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board_radio_calc.h"
#include "os_rf_check.h"
#include "os_rf_cut.h"
#include "os_rf_iq.h"
#include "os_rf_pulses.h"
#include "os_rf_ring.h"
#include "os_rf_wmbus.h"
#include "os_svc.h"

static int s_fail;

#define CHECK(what, cond)                  \
    do {                                   \
        if (!(cond)) {                     \
            printf("FAIL %s\n", what);     \
            s_fail++;                      \
        }                                  \
    } while (0)

/* --- the ring ---------------------------------------------------------------- */

typedef struct {
    uint32_t seq;
    uint32_t plen;
} head_t;

static uint8_t byte_of(uint32_t seq, uint32_t i)
{
    return (uint8_t)(seq * 31u + i * 7u + 1u);
}

static void ring_tests(void)
{
    uint8_t buf[200];
    os_rf_ring_t r;
    os_rf_ring_init(&r, buf, sizeof buf);

    head_t h = {0};
    uint32_t plen = 0;
    CHECK("empty get", !os_rf_ring_get(&r, &h, sizeof h, NULL, 0, &plen));

    /* An entry costs 4 (length) + 8 (head) + payload. */
    uint8_t p[256];
    CHECK("too big", !os_rf_ring_put(&r, &h, sizeof h, p, 189));
    CHECK("exactly full", os_rf_ring_put(&r, &h, sizeof h, p, 188));
    CHECK("no room", !os_rf_ring_put(&r, &h, sizeof h, NULL, 0));
    CHECK("drain", os_rf_ring_get(&r, &h, sizeof h, p, sizeof p, &plen) && plen == 188);
    CHECK("used 0", r.used == 0 && r.peak == 200);

    /* Random sizes against a FIFO of what was put, many times round. */
    srand(1);
    uint32_t put_seq = 0, get_seq = 0, q_len[64], q_seq[64], q_n = 0, q_first = 0;
    for (int step = 0; step < 20000; step++) {
        if (rand() % 2 && q_n < 64) {
            head_t w = {put_seq, (uint32_t)(rand() % 60)};
            for (uint32_t i = 0; i < w.plen; i++) {
                p[i] = byte_of(w.seq, i);
            }
            if (os_rf_ring_put(&r, &w, sizeof w, p, w.plen)) {
                q_len[(q_first + q_n) % 64] = w.plen;
                q_seq[(q_first + q_n) % 64] = w.seq;
                q_n++;
            }
            put_seq++;
        } else {
            uint8_t out[64];
            const uint32_t cap = (uint32_t)(rand() % 64);
            head_t g = {0};
            const bool got = os_rf_ring_get(&r, &g, sizeof g, out, cap, &plen);
            CHECK("get iff queued", got == (q_n > 0));
            if (!got) {
                continue;
            }
            CHECK("seq", g.seq == q_seq[q_first]);
            CHECK("plen", plen == q_len[q_first] && g.plen == plen);
            for (uint32_t i = 0; i < plen && i < cap; i++) {
                if (out[i] != byte_of(g.seq, i)) {
                    printf("FAIL payload seq %u byte %u\n", g.seq, i);
                    s_fail++;
                    break;
                }
            }
            q_first = (q_first + 1) % 64;
            q_n--;
            get_seq++;
        }
    }
    CHECK("made progress", get_seq > 5000);
}

/* --- the checks ---------------------------------------------------------------- */

static os_rf_cfg_t packet(uint32_t hz, uint32_t bitrate, uint32_t dev, uint8_t sync_bits, uint16_t len)
{
    os_rf_cfg_t c;
    memset(&c, 0, sizeof c);
    c.size = sizeof c;
    c.mode = OS_RF_PACKET;
    c.freq_hz = hz;
    c.mod = OS_RF_MOD_FSK;
    c.bitrate = bitrate;
    c.deviation_hz = dev;
    c.sync[0] = 0x54;
    c.sync[1] = 0x3D;
    c.sync_bits = sync_bits;
    c.length = len;
    return c;
}

static os_rf_err_t check(board_radio_chip_t chip, const os_rf_cfg_t *c)
{
    board_radio_caps_t caps;
    board_radio_caps_of(chip, &caps);
    board_radio_rx_cfg_t out;
    uint32_t ring = 0;
    uint32_t decode = 0;
    return os_rf_check(&caps, c, &out, &ring, &decode);
}

static void check_tests(void)
{
    /* wM-Bus T1 as PACKET, as measured: 100 kchip/s +-50 kHz at 868.95 MHz. */
    os_rf_cfg_t t1 = packet(868950000u, 100000u, 50000u, 16, 255);
    CHECK("t1 lr2021", check(BOARD_RADIO_LR2021, &t1) == OS_RF_OK);
    CHECK("t1 sx1262", check(BOARD_RADIO_SX1262, &t1) == OS_RF_OK);
    CHECK("t1 cc1101", check(BOARD_RADIO_CC1101, &t1) == OS_RF_OK);

    os_rf_cfg_t c = t1;
    c.length = 512;
    CHECK("512 on lr2021", check(BOARD_RADIO_LR2021, &c) == OS_RF_OK);
    CHECK("512 on sx1262", check(BOARD_RADIO_SX1262, &c) == OS_RF_E_LENGTH);
    c.length = 0;
    CHECK("length 0", check(BOARD_RADIO_LR2021, &c) == OS_RF_E_LENGTH);

    /* The RS41's 64-bit sync: LR2021 and SX1262 yes, the CC1101 no. */
    c = packet(403000000u, 4800u, 2400u, 64, 320);
    c.mod = OS_RF_MOD_GFSK_BT05;
    CHECK("rs41 lr2021", check(BOARD_RADIO_LR2021, &c) == OS_RF_OK);
    CHECK("rs41 cc1101 sync", check(BOARD_RADIO_CC1101, &c) == OS_RF_E_SYNC);
    c.sync_bits = 12;
    CHECK("sync not bytes", check(BOARD_RADIO_LR2021, &c) == OS_RF_E_SYNC);
    c.sync_bits = 0;
    CHECK("sync 0", check(BOARD_RADIO_LR2021, &c) == OS_RF_E_SYNC);

    /* Bands: the CC1101 has a hole at 380 MHz and stops at 928; AIS at 162. */
    c = packet(380000000u, 4800u, 2400u, 16, 32);
    CHECK("cc1101 380 MHz", check(BOARD_RADIO_CC1101, &c) == OS_RF_E_FREQ);
    c.freq_hz = 162025000u;
    CHECK("ais cc1101", check(BOARD_RADIO_CC1101, &c) == OS_RF_E_FREQ);
    CHECK("ais lr2021", check(BOARD_RADIO_LR2021, &c) == OS_RF_OK);

    /* GFSK BT 1.0: not on the CC1101. */
    c = t1;
    c.mod = OS_RF_MOD_GFSK_BT10;
    CHECK("bt1 cc1101", check(BOARD_RADIO_CC1101, &c) == OS_RF_E_MODE);
    c.mod = (os_rf_mod_t)77;
    CHECK("mod 77", check(BOARD_RADIO_LR2021, &c) == OS_RF_E_MODE);

    c = t1;
    c.bitrate = 100;
    CHECK("bitrate low", check(BOARD_RADIO_LR2021, &c) == OS_RF_E_BITRATE);
    c = t1;
    c.deviation_hz = 0;
    CHECK("deviation 0", check(BOARD_RADIO_LR2021, &c) == OS_RF_E_DEVIATION);
    /* 300 kbps +-100 kHz wants a 750 kHz filter; the SX1262 stops at 467. */
    c = t1;
    c.bitrate = 300000u;
    c.deviation_hz = 100000u;
    CHECK("wide sx1262", check(BOARD_RADIO_SX1262, &c) == OS_RF_E_BW);
    c = t1;
    c.ring_bytes = 100;
    CHECK("ring tiny", check(BOARD_RADIO_LR2021, &c) == OS_RF_E_ARG);

    /* FRAME wM-Bus: the LR2021's modem, T1 and C1 only, 868.95 by default. */
    os_rf_cfg_t f;
    memset(&f, 0, sizeof f);
    f.size = sizeof f;
    f.mode = OS_RF_FRAME;
    f.proto = OS_RF_PROTO_WMBUS;
    f.proto_mode = OS_RF_WMBUS_C1;
    board_radio_caps_t caps;
    board_radio_caps_of(BOARD_RADIO_LR2021, &caps);
    board_radio_rx_cfg_t out;
    uint32_t ring = 0;
    uint32_t decode = 0;
    CHECK("c1 lr2021", os_rf_check(&caps, &f, &out, &ring, &decode) == OS_RF_OK);
    CHECK("c1 freq", out.freq_hz == 868950000u && out.kind == BOARD_RADIO_RX_WMBUS && out.wmbus_mode == 5);
    CHECK("c1 ring", ring == 64u * 1024u && decode == 0);
    f.proto_mode = OS_RF_WMBUS_T1C1;
    CHECK("t1c1 not on the modem", check(BOARD_RADIO_LR2021, &f) == OS_RF_E_PROTO);
    /* The others: a 255-byte packet after 0x543D at 100 kbps, decoded. */
    board_radio_caps_of(BOARD_RADIO_CC1101, &caps);
    CHECK("t1c1 cc1101", os_rf_check(&caps, &f, &out, &ring, &decode) == OS_RF_OK);
    CHECK("t1c1 packet", out.kind == BOARD_RADIO_RX_PACKET && out.bitrate == 100000u &&
                             out.deviation_hz == 50000u && out.sync_bits == 16 && out.sync[0] == 0x54 &&
                             out.sync[1] == 0x3D && out.length == 255 && out.freq_hz == 868950000u);
    CHECK("t1c1 decode", decode == ((1u << OS_RF_WMBUS_T1) | (1u << OS_RF_WMBUS_C1)));
    f.proto_mode = OS_RF_WMBUS_C1;
    board_radio_caps_of(BOARD_RADIO_SX1262, &caps);
    CHECK("c1 sx1262", os_rf_check(&caps, &f, &out, &ring, &decode) == OS_RF_OK &&
                           decode == (1u << OS_RF_WMBUS_C1));
    board_radio_caps_of(BOARD_RADIO_LR2021, &caps);
    f.proto_mode = 0; /* S1: not offered */
    CHECK("s1", check(BOARD_RADIO_LR2021, &f) == OS_RF_E_PROTO);
    f.proto_mode = OS_RF_WMBUS_T1;
    f.proto = (os_rf_proto_t)2;
    CHECK("proto 2", check(BOARD_RADIO_LR2021, &f) == OS_RF_E_PROTO);

    os_rf_cfg_t m = t1;
    m.mode = (os_rf_mode_t)(OS_RF_PACKET | OS_RF_FRAME);
    CHECK("two modes", check(BOARD_RADIO_LR2021, &m) == OS_RF_E_MODE);

    os_rf_info_t info;
    os_rf_info_from_caps(BOARD_RADIO_LR2021, &caps, &info);
    CHECK("info modes", info.modes == (OS_RF_PACKET | OS_RF_FRAME | OS_RF_PULSES | OS_RF_LORA | OS_RF_IQ));
    CHECK("info wmbus", info.wmbus_modes == ((1u << 1) | (1u << 5)) && info.protocols == 2u);
    board_radio_caps_of(BOARD_RADIO_CC1101, &caps);
    os_rf_info_from_caps(BOARD_RADIO_CC1101, &caps, &info);
    CHECK("cc1101 wmbus", info.wmbus_modes == ((1u << 1) | (1u << 5) | (1u << 13)) && info.protocols == 2u);
    CHECK("cc1101 info", info.modes == (OS_RF_PACKET | OS_RF_FRAME | OS_RF_PULSES) && info.band_count == 3 && info.on_accessory &&
                             !info.pauses_mesh && info.bands[1].lo_hz == 387000000u &&
                             info.os_chip == OS_CHIP_CC1101);
}

/* --- the wM-Bus decoder ------------------------------------------------------ */

/* rtl-wmbus's encode_channel_3outof6(), small-table form, for the wire side. */
static size_t rtl_encode_3of6(uint8_t *enc, const uint8_t *p, size_t n)
{
    static const uint8_t tab[16] = {
        0x16, 0x0D, 0x0E, 0x0B, 0x1C, 0x19, 0x1A, 0x13, 0x2C, 0x25, 0x26, 0x23, 0x34, 0x31, 0x32, 0x29,
    };
    const uint8_t *const begin = enc;
    const size_t n2 = n & ~(size_t)1;
    size_t i;
    for (i = 0; i < n2; i += 2) {
        const unsigned t = ((unsigned)tab[p[i] >> 4] << 18) | ((unsigned)tab[p[i] & 0xF] << 12) |
                           ((unsigned)tab[p[i + 1] >> 4] << 6) | (unsigned)tab[p[i + 1] & 0xF];
        *enc++ = (uint8_t)(t >> 16);
        *enc++ = (uint8_t)(t >> 8);
        *enc++ = (uint8_t)t;
    }
    if (n & 1) {
        unsigned t = ((unsigned)tab[p[i] >> 4] << 18) | ((unsigned)tab[p[i] & 0xF] << 12);
        t |= (p[i] & 1) ? 0x14u << 6 : 0x28u << 6;
        *enc++ = (uint8_t)(t >> 16);
        *enc++ = (uint8_t)(t >> 8);
    } else {
        *enc++ = (p[i - 1] & 1) ? 0x55 : 0xAA;
    }
    return (size_t)(enc - begin);
}

/* A frame (C field on, `n` bytes) put on the wire in format A, the layout
 * rtl-wmbus's cook_pkt() takes apart: L, 9 bytes, CRC, then 16 and a CRC. */
static size_t wire_a(const uint8_t *frame, size_t n, uint8_t *w)
{
    uint8_t all[256];
    all[0] = (uint8_t)n;
    memcpy(all + 1, frame, n);
    size_t at = 0;
    size_t o = 0;
    size_t left = n + 1;
    for (int i = 0; left; i++) {
        const size_t take = i == 0 ? 10 : (left < 16 ? left : 16);
        memcpy(w + o, all + at, take);
        const uint16_t crc = os_rf_wmbus_crc(all + at, take);
        w[o + take] = (uint8_t)(crc >> 8);
        w[o + take + 1] = (uint8_t)crc;
        o += take + 2;
        at += take;
        left -= take;
    }
    return o;
}

/* Format B, as rtl-wmbus's cook_pkt_b_frame_type(): L counts the CRCs; one
 * CRC after the first 126 bytes (L included), one after the rest. */
static size_t wire_b(const uint8_t *frame, size_t n, uint8_t *w)
{
    const size_t crcs = n + 1 + 2 > 128 ? 2 : 1;
    w[0] = (uint8_t)(n + 2 * crcs);
    const size_t first = crcs == 2 ? 125 : n;
    memcpy(w + 1, frame, first);
    uint16_t crc = os_rf_wmbus_crc(w, first + 1);
    w[first + 1] = (uint8_t)(crc >> 8);
    w[first + 2] = (uint8_t)crc;
    size_t o = first + 3;
    if (crcs == 2) {
        memcpy(w + o, frame + first, n - first);
        crc = os_rf_wmbus_crc(w + o, n - first);
        o += n - first;
        w[o++] = (uint8_t)(crc >> 8);
        w[o++] = (uint8_t)crc;
    }
    return o;
}

/* What the CC1101 took after 0x543D, 255 bytes at 100 kbps, from two meters
 * near the bench: a Techem heat meter in T1 and a Techem radio converter in
 * C1. The frames are what a Python decoder written apart from this one makes
 * of them (3-of-6 by table, format A by EN 13757-4); every CRC passes. */
static const uint8_t k_t1_raw[255] = {
    0x2D, 0xA7, 0x1C, 0x6A, 0xC6, 0x56, 0x70, 0xB5, 0x96, 0xB0, 0xB6, 0x4D, 0x38, 0xE7, 0x0B, 0x9A,
    0x3D, 0x26, 0x98, 0xD5, 0x96, 0x8E, 0x92, 0xDC, 0x95, 0xCC, 0x56, 0x59, 0x66, 0x96, 0x95, 0xA5,
    0x8E, 0x59, 0x65, 0x96, 0x4E, 0x5B, 0x0D, 0x66, 0x94, 0xF2, 0x34, 0xEC, 0x4B, 0x5B, 0x1A, 0x4E,
    0xD1, 0xA5, 0x8B, 0x59, 0x65, 0x96, 0x59, 0x65, 0x96, 0x59, 0x65, 0x96, 0x59, 0x65, 0x96, 0x59,
    0x65, 0x96, 0x59, 0x65, 0x96, 0x9A, 0x53, 0x8E, 0x59, 0x65, 0x96, 0x59, 0x65, 0x96, 0x95, 0x6C,
    0x4B, 0xD3, 0x43, 0x8D, 0x2E, 0x54, 0xCD, 0x35, 0x33, 0x6C, 0x64, 0xB6, 0x72, 0x34, 0xE8, 0xA9,
    0xA4, 0x81, 0xB4, 0x40, 0x40, 0x19, 0x7C, 0x8D, 0x1C, 0x7C, 0x06, 0x4E, 0x45, 0x30, 0x34, 0x04,
    0x00, 0x40, 0x64, 0xB2, 0x4D, 0x42, 0x14, 0x10, 0xA4, 0xF0, 0xA9, 0x50, 0x09, 0xF8, 0x00, 0x68,
    0xE0, 0x10, 0x72, 0x97, 0x82, 0x88, 0x00, 0x84, 0x52, 0xB5, 0x52, 0x47, 0xB3, 0x80, 0x8A, 0x4D,
    0x0C, 0x58, 0x39, 0x59, 0x27, 0x95, 0x80, 0x94, 0x64, 0x39, 0x20, 0xB6, 0x76, 0x03, 0x02, 0xBE,
    0x83, 0x65, 0x05, 0x60, 0xC9, 0x92, 0xA9, 0x22, 0x41, 0x71, 0xD0, 0xB0, 0x41, 0x0C, 0xC2, 0xE2,
    0x3C, 0x8A, 0x82, 0x52, 0x10, 0x11, 0x43, 0xD2, 0xB5, 0x84, 0x4F, 0x48, 0x28, 0x43, 0x38, 0x00,
    0x0E, 0x59, 0x31, 0x13, 0x95, 0x84, 0xEC, 0xAD, 0xB5, 0x40, 0x78, 0x11, 0x01, 0x80, 0x52, 0x3E,
    0xAD, 0x84, 0xD1, 0xC9, 0xD0, 0x54, 0x50, 0x45, 0x08, 0x05, 0x49, 0x38, 0x07, 0xBE, 0x65, 0x18,
    0x80, 0xA1, 0xD9, 0x23, 0xC7, 0x07, 0x82, 0x53, 0xB2, 0x2B, 0x84, 0x16, 0x02, 0xB4, 0x57, 0x13,
    0x36, 0x88, 0x1D, 0x48, 0x37, 0xA2, 0xD6, 0x08, 0xA0, 0xBA, 0x14, 0x21, 0x1D, 0x03, 0x6C,
};

static const uint8_t k_t1_frame[54] = {
    0x44, 0x68, 0x50, 0x43, 0x00, 0x83, 0x51, 0x22, 0x43, 0xA1, 0x00, 0xBF, 0x34, 0x94, 0xD0, 0x00,
    0x60, 0x96, 0x02, 0x00, 0x00, 0x79, 0x81, 0x5F, 0x7E, 0x0D, 0xF2, 0xC6, 0x03, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x90, 0xD3, 0xCC,
    0x21, 0x39, 0x71, 0x17, 0x18, 0x53,
};

static const uint8_t k_c1_raw[255] = {
    0x54, 0xCD, 0x6E, 0x44, 0x68, 0x50, 0x83, 0x96, 0x72, 0x00, 0x52, 0x37, 0xFD, 0xED, 0x8C, 0x00,
    0xE1, 0x90, 0x0F, 0x00, 0x2C, 0x25, 0x87, 0x33, 0x03, 0x00, 0xE0, 0xB2, 0x47, 0xE9, 0x7F, 0x30,
    0xF3, 0xD7, 0x4A, 0xD0, 0x72, 0x83, 0x38, 0x86, 0x79, 0x24, 0x23, 0xFE, 0x06, 0xFE, 0x00, 0x40,
    0xB1, 0x63, 0x07, 0x10, 0x34, 0x9C, 0x41, 0x26, 0xEC, 0x71, 0x9F, 0x6E, 0x03, 0x10, 0x6E, 0x16,
    0x35, 0x04, 0x8A, 0x80, 0x76, 0x26, 0xC9, 0x0B, 0xAD, 0x2C, 0xAB, 0xDD, 0x94, 0xED, 0x28, 0x90,
    0xFE, 0x65, 0x49, 0x58, 0x7B, 0x0F, 0x22, 0x51, 0xA4, 0xAC, 0x2A, 0xBE, 0xBC, 0xA0, 0x04, 0x1B,
    0x24, 0x7B, 0x48, 0x89, 0x12, 0x11, 0xAF, 0xB2, 0xED, 0x68, 0x1A, 0xFF, 0x67, 0xCB, 0x63, 0x52,
    0xBA, 0x36, 0x68, 0xA3, 0x07, 0x4F, 0xCD, 0xCD, 0x06, 0xB6, 0x25, 0x9C, 0x0F, 0xAD, 0xF2, 0x22,
    0x4F, 0x2A, 0x32, 0xB0, 0x8D, 0x9A, 0x02, 0xA1, 0x4C, 0xF0, 0x27, 0xB0, 0x12, 0xA0, 0x4F, 0x80,
    0x50, 0xA6, 0x20, 0x2B, 0x96, 0x01, 0xC1, 0xC4, 0x0F, 0x62, 0x03, 0x88, 0x85, 0x29, 0x07, 0x62,
    0xA1, 0x3E, 0x00, 0xA0, 0xB9, 0x44, 0x3F, 0x08, 0x21, 0x00, 0x44, 0x12, 0x98, 0x80, 0x10, 0xC0,
    0x20, 0x29, 0xDE, 0x25, 0x00, 0x14, 0x82, 0x15, 0x3E, 0x4C, 0x94, 0x04, 0x0B, 0x3D, 0x75, 0xDB,
    0xE1, 0x00, 0x68, 0x4C, 0xBA, 0xE4, 0x1C, 0x51, 0x01, 0x26, 0x25, 0xA7, 0x08, 0x27, 0x20, 0x00,
    0x1E, 0x2E, 0x86, 0x80, 0x81, 0x79, 0x32, 0x04, 0x20, 0x41, 0xF2, 0x04, 0xB8, 0x44, 0x76, 0x1D,
    0x83, 0x0F, 0x03, 0x3A, 0x33, 0x60, 0x2C, 0x10, 0x19, 0xC5, 0x8C, 0x13, 0xA0, 0x03, 0xC3, 0xDD,
    0x08, 0xF1, 0x2B, 0x21, 0x00, 0x12, 0x11, 0xBE, 0x2C, 0x02, 0x16, 0xC4, 0x05, 0x54, 0x1B,
};

static const uint8_t k_c1_frame[110] = {
    0x44, 0x68, 0x50, 0x83, 0x96, 0x72, 0x00, 0x52, 0x37, 0x8C, 0x00, 0xE1, 0x90, 0x0F, 0x00, 0x2C,
    0x25, 0x87, 0x33, 0x03, 0x00, 0xE0, 0xB2, 0x47, 0xE9, 0xF3, 0xD7, 0x4A, 0xD0, 0x72, 0x83, 0x38,
    0x86, 0x79, 0x24, 0x23, 0xFE, 0x06, 0xFE, 0x00, 0x40, 0x07, 0x10, 0x34, 0x9C, 0x41, 0x26, 0xEC,
    0x71, 0x9F, 0x6E, 0x03, 0x10, 0x6E, 0x16, 0x35, 0x04, 0x76, 0x26, 0xC9, 0x0B, 0xAD, 0x2C, 0xAB,
    0xDD, 0x94, 0xED, 0x28, 0x90, 0xFE, 0x65, 0x49, 0x58, 0x22, 0x51, 0xA4, 0xAC, 0x2A, 0xBE, 0xBC,
    0xA0, 0x04, 0x1B, 0x24, 0x7B, 0x48, 0x89, 0x12, 0x11, 0xED, 0x68, 0x1A, 0xFF, 0x67, 0xCB, 0x63,
    0x52, 0xBA, 0x36, 0x68, 0xA3, 0x07, 0x4F, 0xCD, 0xCD, 0x25, 0x9C, 0x0F, 0xAD, 0xF2,
};


static void wmbus_tests(void)
{
    /* CRC-16/EN-13757 in the CRC catalogue: check value 0xC2B7. */
    CHECK("crc catalogue", os_rf_wmbus_crc((const uint8_t *)"123456789", 9) == 0xC2B7);

    /* The start of a C1 frame the LR2021's modem took from a Techem meter
     * here (docs/RADIO.md), 40 bytes. */
    static const uint8_t techem[] = {
        0x44, 0x68, 0x50, 0x64, 0x03, 0x63, 0x10, 0x52, 0x37, 0x8C, 0x00, 0x2C, 0x90, 0x0F,
        0x00, 0x2C, 0x25, 0xFD, 0x33, 0x03, 0x00, 0xAD, 0x50, 0x44, 0x18, 0x77, 0x0D, 0x79,
        0x11, 0x72, 0x23, 0x58, 0x69, 0x85, 0x24, 0x23, 0xFE, 0x07, 0xB7, 0x00,
    };
    const size_t n = sizeof techem;
    const uint32_t both = (1u << OS_RF_WMBUS_T1) | (1u << OS_RF_WMBUS_C1);
    uint8_t raw[300];
    uint8_t out[256];
    os_rf_wmbus_frame_t f;

    /* C1, format A, after its 0x54 0xCD; the receiver's 255 bytes run on. */
    memset(raw, 0x5A, sizeof raw);
    raw[0] = 0x54;
    raw[1] = 0xCD;
    wire_a(techem, n, raw + 2);
    CHECK("c1 a", os_rf_wmbus_decode(raw, 255, both, out, sizeof out, &f));
    CHECK("c1 a frame", f.mode == OS_RF_WMBUS_C1 && !f.format_b && f.len == n && f.crc_bad == 0 &&
                            memcmp(out, techem, n) == 0);
    CHECK("c1 not taken in t1", !os_rf_wmbus_decode(raw, 255, 1u << OS_RF_WMBUS_T1, out, sizeof out, &f));
    /* A bad byte in the third block marks that block, and the frame comes. */
    raw[2 + 12 + 18 + 3] ^= 0x10;
    CHECK("c1 block 2 bad", os_rf_wmbus_decode(raw, 255, both, out, sizeof out, &f) && f.crc_bad == 4u);
    raw[2 + 12 + 18 + 3] ^= 0x10;
    /* The header bad: dropped. */
    raw[2 + 4] ^= 0x01;
    CHECK("c1 header bad", !os_rf_wmbus_decode(raw, 255, both, out, sizeof out, &f));
    raw[2 + 4] ^= 0x01;
    /* Cut short: the blocks not received are marked and zero. */
    CHECK("c1 cut", os_rf_wmbus_decode(raw, 2 + 12 + 18 + 5, both, out, sizeof out, &f) &&
                        f.len == n && f.crc_bad == 4u && out[n - 1] == 0);

    /* C1, format B: one CRC under 126 bytes. */
    memset(raw, 0x5A, sizeof raw);
    raw[0] = 0x54;
    raw[1] = 0x3D;
    wire_b(techem, n, raw + 2);
    CHECK("c1 b", os_rf_wmbus_decode(raw, 255, both, out, sizeof out, &f) && f.format_b &&
                      f.mode == OS_RF_WMBUS_C1 && f.len == n && f.crc_bad == 0 && memcmp(out, techem, n) == 0);
    /* And two, past 126: a 150-byte frame. */
    uint8_t big[150];
    for (size_t i = 0; i < sizeof big; i++) {
        big[i] = (uint8_t)(i * 37u + 11u);
    }
    wire_b(big, sizeof big, raw + 2);
    CHECK("c1 b long", os_rf_wmbus_decode(raw, 255, both, out, sizeof out, &f) && f.len == sizeof big &&
                           f.crc_bad == 0 && memcmp(out, big, sizeof big) == 0);
    raw[2 + 140] ^= 0x80;
    CHECK("c1 b block 1 bad", os_rf_wmbus_decode(raw, 255, both, out, sizeof out, &f) && f.crc_bad == 2u);

    /* T1: the wire through rtl-wmbus's 3-of-6 coder, high nibble first. */
    uint8_t wire[300];
    const size_t wn = wire_a(techem, n, wire);
    memset(raw, 0xAA, sizeof raw);
    const size_t rn = rtl_encode_3of6(raw, wire, wn);
    CHECK("t1 length", rn == (wn * 3 + 1) / 2);
    CHECK("t1", os_rf_wmbus_decode(raw, 255, both, out, sizeof out, &f));
    CHECK("t1 frame", f.mode == OS_RF_WMBUS_T1 && f.len == n && f.crc_bad == 0 && memcmp(out, techem, n) == 0);
    CHECK("t1 not taken in c1", !os_rf_wmbus_decode(raw, 255, 1u << OS_RF_WMBUS_C1, out, sizeof out, &f));
    /* 0x000000 is no 3-of-6 code: the bytes it covers fail their block. */
    raw[30] = 0;
    CHECK("t1 symbol bad", os_rf_wmbus_decode(raw, 255, both, out, sizeof out, &f) && f.crc_bad == 2u);

    /* Off the air. */
    CHECK("air t1", os_rf_wmbus_decode(k_t1_raw, sizeof k_t1_raw, both, out, sizeof out, &f) &&
                        f.mode == OS_RF_WMBUS_T1 && f.crc_bad == 0 && f.len == sizeof k_t1_frame &&
                        memcmp(out, k_t1_frame, sizeof k_t1_frame) == 0);
    CHECK("air c1", os_rf_wmbus_decode(k_c1_raw, sizeof k_c1_raw, both, out, sizeof out, &f) &&
                        f.mode == OS_RF_WMBUS_C1 && !f.format_b && f.crc_bad == 0 &&
                        f.len == sizeof k_c1_frame && memcmp(out, k_c1_frame, sizeof k_c1_frame) == 0);

    /* Noise: random packets never pass as frames (a header CRC in 65 536). */
    srand(7);
    int passed = 0;
    for (int i = 0; i < 20000; i++) {
        for (size_t k = 0; k < 255; k++) {
            raw[k] = (uint8_t)rand();
        }
        if (i % 3 == 0) {
            raw[0] = 0x54;
            raw[1] = 0xCD;
        }
        passed += os_rf_wmbus_decode(raw, 255, both, out, sizeof out, &f);
    }
    CHECK("noise", passed <= 2);
}

/* --- IQ: the co-processor ------------------------------------------------- */

/* ESPECTRO §10.2: 80 MS/s with code 12 flat over +-18 MHz, 40 with the PHY's
 * own over +-10, 16 with code 60 over +-5; rid_link's rate codes 0, 1, 2. */
static const os_rf_iq_radio_t C6 = {
    .chip = OS_RF_CHIP_C6, .name = "ESP32-C6", .lo_hz = 1850000000u, .hi_hz = 2700000000u, .gain_max = 79,
    .samples_quick = 4092, .n = 3,
    .view = {{80000000u, 18000000u, 0, 12}, {40000000u, 10000000u, 1, 0xFF}, {16000000u, 5000000u, 2, 60}},
};
/* ESPECTRO §10.6: 20 MS/s for 16, rate code 3, and every burst after a restart. */
static const os_rf_iq_radio_t C5 = {
    .chip = OS_RF_CHIP_C5, .name = "ESP32-C5", .lo_hz = 2095000000u, .hi_hz = 2700000000u, .gain_max = 82,
    .samples_quick = 0, .n = 3,
    .view = {{80000000u, 18000000u, 0, 0}, {40000000u, 10000000u, 1, 0xFF}, {20000000u, 5000000u, 3, 60}},
};

static void iq_tests(void)
{
    os_rf_info_t info;
    os_rf_iq_info(&C6, &info);
    CHECK("iq: the co-processor is chip 4, IQ only", info.chip == OS_RF_CHIP_C6 && info.modes == OS_RF_IQ);
    CHECK("iq: 1850-2700 MHz", info.band_count == 1 && info.bands[0].lo_hz == 1850000000u &&
                                    info.bands[0].hi_hz == 2700000000u);
    CHECK("iq: three rates, fastest first, with their flat width",
        info.iq_rate_count == 3 && info.iq_rate_hz[0] == 80000000u && info.iq_rate_hz[1] == 40000000u &&
            info.iq_rate_hz[2] == 16000000u && info.iq_flat_hz[0] == 18000000u && info.iq_flat_hz[2] == 5000000u);
    CHECK("iq: 16384 a burst, 4092 without a restart, gain to 79, a 16 MHz clock",
        info.iq_samples_max == 16384u && info.iq_samples_quick == 4092u && info.iq_gain_max == 79 &&
            info.iq_clock_hz == 16000000u && info.os_chip == -1);

    os_rf_cfg_t c = {.size = sizeof c, .mode = OS_RF_IQ, .freq_hz = 2147600000u, .iq_rate_hz = 16000000u,
                     .iq_samples = 16384u, .iq_period_ticks = 880000u, .iq_gain = 60};
    os_rf_iq_plan_t p;
    CHECK("iq: a 16 MS/s session", os_rf_iq_check(&C6, &c, &p) == OS_RF_OK);
    CHECK("iq: its request: 2147600 kHz, rate 2, code 60, index 60, 16384",
        p.req.centre_khz == 2147600u && p.req.rate == 2 && p.req.filter == 60 && p.req.gain == 60 &&
            p.req.n == 16384 && p.req.flags == 0);
    CHECK("iq: more than 4092 is the long mode", p.long_bursts && p.period == 880000u && p.rate_hz == 16000000u);
    /* 0 = four bursts of 64 KiB. */
    CHECK("iq: the default ring is four bursts", p.slot_bytes == 65536u && p.slots == 4);
    c.iq_samples = 4092u;
    c.iq_gain = OS_RF_IQ_GAIN_AGC;
    c.iq_rate_hz = 40000000u;
    c.freq_hz = 2442000400u; /* rounds to the kHz */
    CHECK("iq: 4092 at 40 MS/s with the AGC", os_rf_iq_check(&C6, &c, &p) == OS_RF_OK && !p.long_bursts &&
                                                    p.req.gain == 0xFF && p.req.filter == 0xFF && p.req.rate == 1 &&
                                                    p.req.centre_khz == 2442000u);
    /* 4 x 16368 B is below 64 KiB: the ring's own default, 65536 / 16368 = 4. */
    CHECK("iq: a small burst's ring is at least 64 KiB", p.slot_bytes == 16368u && p.slots == 4);
    c.iq_samples = 1;
    CHECK("iq: tiny bursts are held 256 at a time", os_rf_iq_check(&C6, &c, &p) == OS_RF_OK && p.slots == 256);
    c.iq_samples = 0;
    CHECK("iq: no samples", os_rf_iq_check(&C6, &c, &p) == OS_RF_E_SAMPLES);
    c.iq_samples = 16385u;
    CHECK("iq: past the engine", os_rf_iq_check(&C6, &c, &p) == OS_RF_E_SAMPLES);
    c.iq_samples = 16384u;
    c.ring_bytes = 65535u;
    CHECK("iq: a ring that holds no burst", os_rf_iq_check(&C6, &c, &p) == OS_RF_E_SAMPLES);
    c.ring_bytes = 2u * 1024u * 1024u;
    CHECK("iq: a ring past 1 MiB", os_rf_iq_check(&C6, &c, &p) == OS_RF_E_ARG);
    c.ring_bytes = 0;
    c.iq_rate_hz = 20000000u;
    CHECK("iq: a rate not offered", os_rf_iq_check(&C6, &c, &p) == OS_RF_E_RATE);
    c.iq_rate_hz = 80000000u;
    c.iq_gain = 80;
    CHECK("iq: a gain past 79", os_rf_iq_check(&C6, &c, &p) == OS_RF_E_GAIN);
    c.iq_gain = 79;
    c.freq_hz = 1849999999u;
    CHECK("iq: below 1850 MHz", os_rf_iq_check(&C6, &c, &p) == OS_RF_E_FREQ);
    c.freq_hz = 2700000001u;
    CHECK("iq: above 2700 MHz", os_rf_iq_check(&C6, &c, &p) == OS_RF_E_FREQ);
    c.freq_hz = 2700000000u;
    CHECK("iq: 2700 MHz itself", os_rf_iq_check(&C6, &c, &p) == OS_RF_OK);
    c.mode = OS_RF_PACKET;
    CHECK("iq: not PACKET", os_rf_iq_check(&C6, &c, &p) == OS_RF_E_MODE);

    os_rf_iq_info(&C5, &info);
    CHECK("iq: the C5 is chip 5, 2095-2700 MHz, 20 MS/s and no 16", info.chip == OS_RF_CHIP_C5 &&
        info.band_count == 1 && info.bands[0].lo_hz == 2095000000u && info.iq_rate_hz[2] == 20000000u &&
        info.iq_gain_max == 82 && info.iq_samples_quick == 0);
    c = (os_rf_cfg_t){.size = sizeof c, .mode = OS_RF_IQ, .freq_hz = 2437000000u, .iq_rate_hz = 20000000u,
        .iq_samples = 100u, .iq_gain = 82};
    CHECK("iq: a C5 burst of any length restarts it", os_rf_iq_check(&C5, &c, &p) == OS_RF_OK && p.long_bursts &&
        p.req.rate == 3 && p.req.filter == 60 && p.req.gain == 82);
    c.iq_rate_hz = 16000000u;
    CHECK("iq: the C5 has no 16 MS/s", os_rf_iq_check(&C5, &c, &p) == OS_RF_E_RATE);
    c.iq_rate_hz = 20000000u;
    c.freq_hz = 1900000000u;
    CHECK("iq: nor DECT's band", os_rf_iq_check(&C5, &c, &p) == OS_RF_E_FREQ);
}

/* --- IQ cut from the LR2021's stream ------------------------------------------ */

/* Every sample carries its number, 14 bits of it in I and Q: a burst then says
 * itself which of the stream's it holds. */
static int8_t cut_i(uint32_t k)
{
    return (int8_t)((int)(k % 101u) - 50);
}
static int8_t cut_q(uint32_t k)
{
    return (int8_t)((int)(k % 97u) - 48);
}

typedef struct {
    int16_t slot[8][2 * 1000];
    int used, wr, limit;
    uint32_t t[64];
    uint32_t bursts, lost, samples;
    uint32_t base, wrong;
    uint16_t clipped;
} cut_rig_t;

static int16_t *cut_slot(void *ctx)
{
    cut_rig_t *r = (cut_rig_t *)ctx;
    return r->used < r->limit ? r->slot[r->wr] : NULL;
}
static void cut_put(void *ctx, uint32_t t, uint16_t clipped)
{
    cut_rig_t *r = (cut_rig_t *)ctx;
    const uint32_t k = (t - r->base) / 4u; /* its first sample, by its time */
    for (uint32_t i = 0; i < r->samples; i++) {
        r->wrong += r->slot[r->wr][2 * i] != cut_i(k + i) * 4 || r->slot[r->wr][2 * i + 1] != cut_q(k + i) * 4;
    }
    r->t[r->bursts++ % 64] = t;
    r->clipped = clipped;
    r->used++;
    r->wr = (r->wr + 1) % r->limit;
}
static void cut_lose(void *ctx, uint32_t bursts)
{
    ((cut_rig_t *)ctx)->lost += bursts;
}
/* Samples from..to-1 in blocks of uneven size. */
static void cut_play(os_rf_cut_t *c, uint32_t from, uint32_t to)
{
    int8_t iq[2 * 640];
    for (uint32_t k = from, turn = 0; k < to; turn++) {
        uint32_t n = 1u + (turn * 211u) % 640u;
        n = n > to - k ? to - k : n;
        for (uint32_t i = 0; i < n; i++) {
            iq[2 * i] = cut_i(k + i);
            iq[2 * i + 1] = cut_q(k + i);
        }
        os_rf_cut_feed(c, iq, n);
        k += n;
    }
}

static void cut_tests(void)
{
    static cut_rig_t r;
    os_rf_cut_t c;
    const os_rf_cut_out_t out = {cut_slot, cut_put, cut_lose, &r};

    /* The clock wraps in the middle: nothing depends on it. */
    r = (cut_rig_t){.limit = 8, .samples = 1000, .base = 0xFFFFE000u};
    os_rf_cut_init(&c, &out, 1000, 4, 4000);
    os_rf_cut_start(&c, r.base);
    bool gapless = true;
    for (uint32_t k = 0; k < 20; k++) {
        cut_play(&c, k * 1000, (k + 1) * 1000);
        r.used = 0;
        gapless = gapless && r.bursts == k + 1 && r.t[k] == r.base + 4000u * k;
    }
    CHECK("cut: a period of one burst has no gap", gapless && r.lost == 0 && r.wrong == 0);

    /* 300 ticks past the grid's time each: 75 samples between two bursts. */
    r = (cut_rig_t){.limit = 8, .samples = 1000, .base = 50};
    os_rf_cut_init(&c, &out, 1000, 4, 4300);
    os_rf_cut_start(&c, r.base);
    cut_play(&c, 0, 3 * 1075);
    CHECK("cut: a longer period leaves its gap",
        r.bursts == 3 && r.t[1] - r.t[0] == 4300 && r.t[2] - r.t[1] == 4300 && !r.wrong && !r.lost);

    /* A time asked for in the middle of a burst is the next one's. */
    r = (cut_rig_t){.limit = 8, .samples = 1000, .base = 1000};
    os_rf_cut_init(&c, &out, 1000, 4, 0);
    os_rf_cut_start(&c, r.base);
    cut_play(&c, 0, 500);
    os_rf_cut_at(&c, r.base + 4u * 3000u);
    cut_play(&c, 500, 4999);
    CHECK("cut: a timed burst starts on its sample",
        r.bursts == 2 && r.t[1] == r.base + 12000u && !r.wrong && !r.lost);
    /* Between two samples: the one after. */
    os_rf_cut_at(&c, r.base + 4u * 6000u + 1u);
    cut_play(&c, 4999, 8000);
    CHECK("cut: between two samples it takes the later", r.bursts == 4 && r.t[3] == r.base + 4u * 6001u);

    /* Its time gone by: lost, and without a period the next is at once. */
    r = (cut_rig_t){.limit = 8, .samples = 1000, .base = 0};
    os_rf_cut_init(&c, &out, 1000, 4, 0);
    os_rf_cut_start(&c, 0);
    cut_play(&c, 0, 1000);
    os_rf_cut_at(&c, 100);
    cut_play(&c, 1000, 2000);
    CHECK("cut: a time gone by is lost, not taken late", r.bursts == 2 && r.lost == 1 && r.t[1] == 4000);

    /* The app holds both slots over three bursts of a grid. */
    r = (cut_rig_t){.limit = 2, .samples = 1000, .base = 0};
    os_rf_cut_init(&c, &out, 1000, 4, 4000);
    os_rf_cut_start(&c, 0);
    cut_play(&c, 0, 5000);
    const bool held = r.bursts == 2 && r.lost == 3;
    r.used = 0;
    cut_play(&c, 5000, 6000);
    CHECK("cut: with no slot free the grid goes on and counts",
        held && r.bursts == 3 && r.lost == 3 && r.t[2] == 20000 && !r.wrong);

    /* Another frequency: the burst begun is not finished with other samples. */
    cut_play(&c, 6000, 6400);
    r.base = 900000;
    os_rf_cut_start(&c, r.base);
    r.used = 0;
    cut_play(&c, 0, 1000);
    CHECK("cut: a new start drops what was begun", r.bursts == 4 && r.lost == 4 && r.t[3] == 900000 && !r.wrong);

    r = (cut_rig_t){.limit = 1, .samples = 4, .base = 0};
    os_rf_cut_init(&c, &out, 4, 4, 0);
    os_rf_cut_start(&c, 0);
    os_rf_cut_feed(&c, (const int8_t[]){127, 0, 5, -128, 1, 126, -126, 2}, 4);
    CHECK("cut: clipped samples are counted", r.bursts == 1 && r.clipped == 2 && r.slot[0][0] == 508);

    /* What the LR2021 takes. */
    board_radio_caps_t caps;
    os_rf_info_t info;
    uint32_t slots;
    board_radio_caps_of(BOARD_RADIO_LR2021, &caps);
    os_rf_info_from_caps(BOARD_RADIO_LR2021, &caps, &info);
    CHECK("cut: the LR2021 lists IQ at 250 kS/s",
        (info.modes & OS_RF_IQ) && info.iq_rate_count == 1 && info.iq_rate_hz[0] == 250000u &&
            info.iq_flat_hz[0] == 100000u && info.iq_samples_max == 65536u && info.iq_clock_hz == 1000000u);
    os_rf_cfg_t q = {.size = sizeof q, .mode = OS_RF_IQ, .freq_hz = 947400000u, .iq_rate_hz = 250000u,
                     .iq_samples = 4096u, .ring_bytes = 1024u * 1024u, .iq_gain = 11};
    CHECK("cut: a session of 64 bursts", os_rf_cut_check(&caps, &q, &slots) == OS_RF_OK && slots == 64);
    q.iq_samples = 65537u;
    CHECK("cut: a burst too long", os_rf_cut_check(&caps, &q, &slots) == OS_RF_E_SAMPLES);
    q.iq_samples = 65536u;
    q.ring_bytes = 200000u;
    CHECK("cut: a ring too small for one", os_rf_cut_check(&caps, &q, &slots) == OS_RF_E_SAMPLES);
    q.ring_bytes = 0;
    CHECK("cut: four of the longest by default", os_rf_cut_check(&caps, &q, &slots) == OS_RF_OK && slots == 4);
    q.iq_gain = 14;
    CHECK("cut: a gain past the top", os_rf_cut_check(&caps, &q, &slots) == OS_RF_E_GAIN);
    q.iq_gain = 0;
    q.iq_rate_hz = 16000000u;
    CHECK("cut: the co-processor's rate is not its own", os_rf_cut_check(&caps, &q, &slots) == OS_RF_E_RATE);
    q.iq_rate_hz = 250000u;
    q.freq_hz = 1842600000u;
    CHECK("cut: out of its band", os_rf_cut_check(&caps, &q, &slots) == OS_RF_E_FREQ);
    q.freq_hz = 947400000u;
    board_radio_caps_of(BOARD_RADIO_SX1262, &caps);
    CHECK("cut: the SX1262 has none", os_rf_cut_check(&caps, &q, &slots) == OS_RF_E_MODE);
}

/* --- PULSES ------------------------------------------------------------------ */

#define BURSTS_MAX 8
#define BURST_RUNS 2048
static struct {
    int32_t runs[BURST_RUNS];
    uint32_t n;
    bool more;
    float peak, noise;
} s_bursts[BURSTS_MAX];
static int s_burst_count;

static void on_burst(const int32_t *runs, uint32_t n, bool more, float peak, float noise, int64_t t_us, void *ctx)
{
    (void)t_us;
    (void)ctx;
    if (s_burst_count < BURSTS_MAX && n <= BURST_RUNS) {
        memcpy(s_bursts[s_burst_count].runs, runs, n * sizeof(int32_t));
        s_bursts[s_burst_count].n = n;
        s_bursts[s_burst_count].more = more;
        s_bursts[s_burst_count].peak = peak;
        s_bursts[s_burst_count].noise = noise;
    }
    s_burst_count++;
}

/* rtl_433's nexus.c layout: id 0xA3, battery and channel 2 (0x9), 21.4 C
 * (0x0D6), the fixed 0xF, 58 % -- one repeat, sync gap first. */
static uint32_t nexus(int32_t *out)
{
    const uint64_t bits = (0xA3ull << 28) | (0x9ull << 24) | (0x0D6ull << 12) | (0xFull << 8) | 58u;
    uint32_t n = 0;
    out[n++] = 500;
    out[n++] = -4000;
    for (int b = 35; b >= 0; b--) {
        out[n++] = 500;
        out[n++] = (bits >> b) & 1u ? -2000 : -1000;
    }
    out[n++] = 500;
    return n;
}

static int64_t s_now;

static void feed_all(os_rf_pulses_t *p, const int32_t *runs, uint32_t n, float rssi)
{
    for (uint32_t i = 0; i < n; i++) {
        s_now += runs[i] < 0 ? -runs[i] : runs[i];
        os_rf_pulses_feed(p, runs[i], rssi, s_now);
    }
}

/* Noise as an open OOK slicer makes it: short runs, alternating. */
static void noise(os_rf_pulses_t *p, uint32_t count, float rssi)
{
    for (uint32_t i = 0; i < count; i++) {
        const int32_t r = (int32_t)(40u + (i * 37u) % 150u);
        s_now += r;
        os_rf_pulses_feed(p, i % 2u ? -r : r, rssi, s_now);
    }
}

static void pulses_tests(void)
{
    static int32_t buf[16384];
    os_rf_pulses_t p;
    int32_t frame[80];
    const uint32_t fn = nexus(frame);
    CHECK("nexus: 75 runs", fn == 75);

    /* A frame at -60 dBm out of noise at -115: one burst, the frame whole at
     * its end, the quiet that closed it cut to the gap. */
    s_burst_count = 0;
    s_now = 1000;
    os_rf_pulses_init(&p, 0, 0, 0, 0, buf, on_burst, NULL);
    noise(&p, 2000, -115.0f);
    CHECK("noise alone: no burst", s_burst_count == 0);
    feed_all(&p, frame, fn, -60.0f);
    const int32_t quiet = -20000;
    feed_all(&p, &quiet, 1, -115.0f);
    noise(&p, 10, -115.0f);
    CHECK("frame: one burst", s_burst_count == 1);
    const uint32_t n = s_bursts[0].n;
    CHECK("frame: ends on the gap", n > fn && s_bursts[0].runs[n - 1] == -10000);
    CHECK("frame: whole before it", n > fn && memcmp(&s_bursts[0].runs[n - 1 - fn], frame, fn * 4u) == 0);
    /* The pre-trigger: what came before the frame, at most 128 runs, plus the
     * noise run the squelch opened on. */
    CHECK("frame: pre-trigger", n - 1 - fn >= 1 && n - 1 - fn <= OS_RF_PULSES_PRE + 1);
    CHECK("frame: peak", s_bursts[0].peak == -60.0f);
    CHECK("frame: noise", s_bursts[0].noise == -115.0f);
    CHECK("frame: not cut", !s_bursts[0].more);

    /* The LR2021 hands a long quiet over in 20 ms pieces. The pieces are one
     * quiet: none of them reaches the pre-trigger or the burst, and no two
     * runs of one level ever follow each other. */
    s_burst_count = 0;
    os_rf_pulses_init(&p, 0, 0, 0, 0, buf, on_burst, NULL);
    noise(&p, 300, -120.0f);
    const int32_t piece = -20000;
    for (int i = 0; i < 40; i++) {
        feed_all(&p, &piece, 1, -120.0f);
    }
    feed_all(&p, frame, fn, -44.0f);
    for (int i = 0; i < 3; i++) {
        feed_all(&p, &piece, 1, -120.0f);
    }
    feed_all(&p, frame, fn, -44.0f);
    for (int i = 0; i < 3; i++) {
        feed_all(&p, &piece, 1, -120.0f);
    }
    CHECK("pieces of quiet: two bursts", s_burst_count == 2);
    bool alternate = true;
    for (int k = 0; k < 2 && k < s_burst_count; k++) {
        for (uint32_t i = 1; i < s_bursts[k].n; i++) {
            alternate = alternate && (s_bursts[k].runs[i] < 0) != (s_bursts[k].runs[i - 1] < 0);
        }
    }
    CHECK("pieces of quiet: levels alternate", alternate);
    CHECK("pieces of quiet: the frame and the gap only",
          s_bursts[0].n == fn + 1 && memcmp(s_bursts[0].runs, frame, fn * 4u) == 0 &&
              s_bursts[1].n == fn + 1 && s_bursts[1].runs[fn] == -10000);

    /* Under the squelch: 7 dB over the floor is noise, 8 is a burst. */
    s_burst_count = 0;
    os_rf_pulses_init(&p, 0, 0, 0, 0, buf, on_burst, NULL);
    noise(&p, 200, -115.0f);
    feed_all(&p, frame, fn, -108.0f);
    feed_all(&p, &quiet, 1, -115.0f);
    noise(&p, 2, -115.0f);
    CHECK("squelch: 7 dB stays shut", s_burst_count == 0);
    feed_all(&p, frame, fn, -107.0f);
    feed_all(&p, &quiet, 1, -115.0f);
    noise(&p, 2, -115.0f);
    CHECK("squelch: 8 dB opens", s_burst_count == 1);

    /* FSK: the signal never goes quiet, so the burst ends once the RSSI has
     * been low for the gap -- 10 ms of 50 us runs after it falls. */
    s_burst_count = 0;
    os_rf_pulses_init(&p, 0, 0, 0, 0, buf, on_burst, NULL);
    noise(&p, 200, -110.0f);
    int32_t fsk[400];
    for (int i = 0; i < 400; i++) {
        fsk[i] = i % 2 ? -50 : 50;
    }
    feed_all(&p, fsk, 400, -55.0f);
    CHECK("fsk: open while loud", s_burst_count == 0 && p.open);
    feed_all(&p, fsk, 198, -110.0f);
    CHECK("fsk: still open under 10 ms quiet", s_burst_count == 0);
    feed_all(&p, fsk, 4, -110.0f);
    CHECK("fsk: closed after 10 ms quiet", s_burst_count == 1 && !p.open);
    noise(&p, 50, -110.0f);
    CHECK("fsk: noise after it stays out", s_burst_count == 1);

    /* A burst longer than pulse_max comes in pieces. */
    s_burst_count = 0;
    os_rf_pulses_init(&p, 0, 0, 0, 16, buf, on_burst, NULL);
    noise(&p, 50, -115.0f);
    feed_all(&p, frame, fn, -60.0f);
    feed_all(&p, &quiet, 1, -115.0f);
    noise(&p, 2, -115.0f);
    CHECK("pieces: several", s_burst_count >= 5);
    CHECK("pieces: more on all but the last", s_bursts[0].more && s_bursts[1].more && s_bursts[0].n == 16);
    CHECK("pieces: last not more", s_burst_count <= BURSTS_MAX && !s_bursts[s_burst_count - 1].more);

    /* pulse_min_us: a glitch joins the run before it, and the two runs of one
     * level either side of it become one: +500 -30 +600 -> +1130. */
    s_burst_count = 0;
    os_rf_pulses_init(&p, 0, 0, 60, 0, buf, on_burst, NULL);
    noise(&p, 4, -115.0f);
    const int32_t glitch[] = {500, -30, 600, -1000, 500, -20000};
    feed_all(&p, glitch, 6, -60.0f);
    noise(&p, 2, -115.0f);
    CHECK("glitch: one burst", s_burst_count == 1);
    const uint32_t g = s_bursts[0].n;
    CHECK("glitch: joined", g >= 4 && s_bursts[0].runs[g - 4] == 1130 && s_bursts[0].runs[g - 3] == -1000 &&
                                s_bursts[0].runs[g - 2] == 500 && s_bursts[0].runs[g - 1] == -10000);

    /* Without pulse_min_us every run stays, and only equal levels join. */
    s_burst_count = 0;
    os_rf_pulses_init(&p, 0, 0, 0, 0, buf, on_burst, NULL);
    noise(&p, 4, -115.0f);
    const int32_t same[] = {500, 300, -30, 600, -20000};
    feed_all(&p, same, 5, -60.0f);
    noise(&p, 2, -115.0f);
    const uint32_t m = s_bursts[0].n;
    CHECK("raw: kept", s_burst_count == 1 && m >= 4 && s_bursts[0].runs[m - 4] == 800 &&
                           s_bursts[0].runs[m - 3] == -30 && s_bursts[0].runs[m - 2] == 600);

    /* The floor climbs back: one reading of -130 then 20 s at -100. At 1 dB a
     * second it is back at -100, so -95 does not open; a floor that only fell
     * would sit at -130 and open on it. */
    s_burst_count = 0;
    os_rf_pulses_init(&p, 0, 0, 0, 0, buf, on_burst, NULL);
    noise(&p, 2, -130.0f);
    for (int i = 0; i < 200; i++) {
        noise(&p, 2, -100.0f);
        s_now += 100000;
    }
    CHECK("floor: back up", p.floor >= -100.5f && p.floor <= -100.0f);
    feed_all(&p, frame, fn, -95.0f);
    feed_all(&p, &quiet, 1, -100.0f);
    noise(&p, 2, -100.0f);
    CHECK("floor: 5 dB over it is noise", s_burst_count == 0);

    /* A radio that stops sending runs: tick closes the burst after the gap. */
    s_burst_count = 0;
    os_rf_pulses_init(&p, 0, 0, 0, 0, buf, on_burst, NULL);
    noise(&p, 20, -115.0f);
    feed_all(&p, frame, fn, -60.0f);
    os_rf_pulses_tick(&p, s_now + 5000);
    CHECK("tick: not yet", s_burst_count == 0);
    os_rf_pulses_tick(&p, s_now + 10000);
    CHECK("tick: closed", s_burst_count == 1 && s_bursts[0].runs[s_bursts[0].n - 1] == 500);

    /* The request checks. */
    board_radio_caps_t caps;
    os_rf_cfg_t c = {0};
    board_radio_rx_cfg_t out;
    uint32_t ring = 0;
    uint32_t decode = 0;
    c.size = sizeof c;
    c.mode = OS_RF_PULSES;
    c.freq_hz = 433920000u;
    board_radio_caps_of(BOARD_RADIO_LR2021, &caps);
    CHECK("pulses: lr2021 ook", os_rf_check(&caps, &c, &out, &ring, &decode) == OS_RF_OK &&
                                    out.kind == BOARD_RADIO_RX_PULSES && out.freq_hz == 433920000u &&
                                    ring == OS_RF_RING_DEFAULT);
    c.pulse_mod = OS_RF_PULSE_FSK;
    c.deviation_hz = 40000u;
    CHECK("pulses: lr2021 fsk", os_rf_check(&caps, &c, &out, &ring, &decode) == OS_RF_OK &&
                                    out.pulse_mod == BOARD_RADIO_PULSE_FSK && out.deviation_hz == 40000u);
    board_radio_caps_of(BOARD_RADIO_SX1262, &caps);
    CHECK("pulses: sx1262 fsk", os_rf_check(&caps, &c, &out, &ring, &decode) == OS_RF_OK &&
                                    out.pulse_mod == BOARD_RADIO_PULSE_FSK && out.deviation_hz == 40000u);
    board_radio_caps_of(BOARD_RADIO_CC1101, &caps);
    c.deviation_hz = 28560u;
    CHECK("pulses: cc1101 fsk", os_rf_check(&caps, &c, &out, &ring, &decode) == OS_RF_OK &&
                                    out.pulse_mod == BOARD_RADIO_PULSE_FSK && out.deviation_hz == 28560u);
    c.freq_hz = 500000000u;
    CHECK("pulses: cc1101 between bands", os_rf_check(&caps, &c, &out, &ring, &decode) == OS_RF_E_FREQ);
    c.freq_hz = 433920000u;
    c.pulse_gap_us = 999u;
    CHECK("pulses: gap under 1 ms", os_rf_check(&caps, &c, &out, &ring, &decode) == OS_RF_E_PULSE);
    c.pulse_gap_us = 1000000u;
    CHECK("pulses: gap of 1 s", os_rf_check(&caps, &c, &out, &ring, &decode) == OS_RF_OK);
    c.pulse_squelch_db = 61;
    CHECK("pulses: squelch past 60", os_rf_check(&caps, &c, &out, &ring, &decode) == OS_RF_E_PULSE);
    c.pulse_squelch_db = 0;
    c.pulse_min_us = 10001u;
    CHECK("pulses: minimum past 10 ms", os_rf_check(&caps, &c, &out, &ring, &decode) == OS_RF_E_PULSE);
    c.pulse_min_us = 0;
    c.pulse_max = 15u;
    CHECK("pulses: max under 16", os_rf_check(&caps, &c, &out, &ring, &decode) == OS_RF_E_PULSE);
    c.pulse_max = 16384u;
    CHECK("pulses: 16384 runs need a bigger ring", os_rf_check(&caps, &c, &out, &ring, &decode) == OS_RF_E_ARG);
    c.ring_bytes = 128u * 1024u;
    CHECK("pulses: and fit in 128 KiB", os_rf_check(&caps, &c, &out, &ring, &decode) == OS_RF_OK);
    c.bw_hz = 812501u;
    CHECK("pulses: a filter past the chip's", os_rf_check(&caps, &c, &out, &ring, &decode) == OS_RF_E_BW);

    os_rf_info_t info;
    board_radio_caps_of(BOARD_RADIO_CC1101, &caps);
    os_rf_info_from_caps(BOARD_RADIO_CC1101, &caps, &info);
    CHECK("info: cc1101 pulses", (info.modes & OS_RF_PULSES) &&
                                     info.pulse_mods == ((1u << OS_RF_PULSE_OOK) | (1u << OS_RF_PULSE_FSK)) &&
                                     info.pulse_res_us == 1);
    board_radio_caps_of(BOARD_RADIO_LR2021, &caps);
    os_rf_info_from_caps(BOARD_RADIO_LR2021, &caps, &info);
    CHECK("info: lr2021 both", (info.modes & OS_RF_PULSES) &&
                                   info.pulse_mods == ((1u << OS_RF_PULSE_OOK) | (1u << OS_RF_PULSE_FSK)) &&
                                   info.pulse_res_us == 8);
}

static os_rf_cfg_t lora(uint32_t hz, uint32_t bw, uint16_t sfs)
{
    os_rf_cfg_t c;
    memset(&c, 0, sizeof c);
    c.size = sizeof c;
    c.mode = OS_RF_LORA;
    c.freq_hz = hz;
    c.bw_hz = bw;
    c.sync[0] = 0x34;
    c.sync_bits = 8;
    c.lora_sfs = sfs;
    return c;
}

#define SF(n) (1u << (n))

static void lora_tests(void)
{
    board_radio_caps_t caps;
    os_rf_info_t info;
    board_radio_caps_of(BOARD_RADIO_LR2021, &caps);
    os_rf_info_from_caps(BOARD_RADIO_LR2021, &caps, &info);
    CHECK("lora lr2021 info", (info.modes & OS_RF_LORA) && info.lora_sf_count == 4 && info.lora_bw_count == 6 &&
                                  info.lora_bw_hz[3] == 125000u && info.lora_sfs == 0x1FE0u);

    /* LoRaWAN's RX2: SF9 to SF12 at once, inverted. */
    os_rf_cfg_t c = lora(869525000u, 0, SF(9) | SF(10) | SF(11) | SF(12));
    c.lora_invert_iq = 1;
    board_radio_rx_cfg_t out;
    uint32_t ring = 0;
    uint32_t decode = 0;
    CHECK("lora rx2 lr2021", os_rf_check(&caps, &c, &out, &ring, &decode) == OS_RF_OK);
    CHECK("lora defaults", out.kind == BOARD_RADIO_RX_LORA && out.bw_hz == 125000u && out.lora_preamble == 8 &&
                               out.sync[0] == 0x34 && out.lora_invert_iq && out.lora_sfs == c.lora_sfs && !decode);
    CHECK("lora four on sx1262", check(BOARD_RADIO_SX1262, &c) == OS_RF_E_SF);
    CHECK("lora on cc1101", check(BOARD_RADIO_CC1101, &c) == OS_RF_E_MODE);

    c = lora(433775000u, 125000u, SF(12));
    CHECK("aprs sx1262", check(BOARD_RADIO_SX1262, &c) == OS_RF_OK);
    CHECK("aprs lr2021", check(BOARD_RADIO_LR2021, &c) == OS_RF_OK);
    c.sync_bits = 16;
    CHECK("lora two-byte sync", check(BOARD_RADIO_LR2021, &c) == OS_RF_E_SYNC);
    c = lora(2450000000u, 125000u, SF(12));
    CHECK("lora 2.4 GHz", check(BOARD_RADIO_LR2021, &c) == OS_RF_E_FREQ);
    c = lora(433775000u, 100000u, SF(12));
    CHECK("lora odd bandwidth", check(BOARD_RADIO_LR2021, &c) == OS_RF_E_BW);
    c.bw_hz = 20830u;
    CHECK("lora 20.8k sx1262", check(BOARD_RADIO_SX1262, &c) == OS_RF_OK);
    CHECK("lora 20.8k lr2021", check(BOARD_RADIO_LR2021, &c) == OS_RF_E_BW);

    /* The LR2021 driver's rules for its side detectors. */
    const struct {
        const char *name;
        uint32_t bw;
        uint16_t sfs;
        os_rf_err_t want;
    } sf[] = {
        {"none", 125000u, 0, OS_RF_E_SF},
        {"sf4", 125000u, SF(4), OS_RF_E_SF},
        {"sf13", 125000u, SF(13), OS_RF_E_SF},
        {"five", 125000u, SF(7) | SF(8) | SF(9) | SF(10) | SF(11), OS_RF_E_SF},
        {"4 apart", 125000u, SF(7) | SF(11), OS_RF_OK},
        {"5 apart", 125000u, SF(7) | SF(12), OS_RF_E_SF},
        {"500k three", 500000u, SF(7) | SF(8) | SF(9), OS_RF_OK},
        {"500k four", 500000u, SF(7) | SF(8) | SF(9) | SF(10), OS_RF_E_SF},
        {"500k sf10 two", 500000u, SF(10) | SF(11), OS_RF_OK},
        {"500k sf10 three", 500000u, SF(10) | SF(11) | SF(12), OS_RF_E_SF},
    };
    for (size_t i = 0; i < sizeof sf / sizeof sf[0]; i++) {
        c = lora(868100000u, sf[i].bw, sf[i].sfs);
        CHECK(sf[i].name, check(BOARD_RADIO_LR2021, &c) == sf[i].want);
    }

    /* An app built against 1.4's shorter cfg asks for no spreading factor. */
    c = lora(868100000u, 125000u, 0);
    CHECK("lora zero-extended", check(BOARD_RADIO_LR2021, &c) == OS_RF_E_SF);
}

int main(void)
{
    ring_tests();
    check_tests();
    wmbus_tests();
    iq_tests();
    cut_tests();
    pulses_tests();
    lora_tests();
    if (s_fail) {
        printf("os_rf: %d failed\n", s_fail);
        return 1;
    }
    printf("os_rf: ok\n");
    return 0;
}
