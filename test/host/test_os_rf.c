/*
 * os_rf's ring and its request checks. The ring against a model queue,
 * entry by entry, across many wraps; the checks against hand-written
 * expectations for each chip's caps (board_radio_calc.c).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board_radio_calc.h"
#include "os_rf_check.h"
#include "os_rf_ring.h"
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
    return os_rf_check(&caps, c, &out, &ring);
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
    CHECK("c1 lr2021", os_rf_check(&caps, &f, &out, &ring) == OS_RF_OK);
    CHECK("c1 freq", out.freq_hz == 868950000u && out.kind == BOARD_RADIO_RX_WMBUS && out.wmbus_mode == 5);
    CHECK("c1 ring", ring == 64u * 1024u);
    CHECK("c1 sx1262", check(BOARD_RADIO_SX1262, &f) == OS_RF_E_PROTO);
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
    CHECK("info modes", info.modes == (OS_RF_PACKET | OS_RF_FRAME));
    CHECK("info wmbus", info.wmbus_modes == ((1u << 1) | (1u << 5)) && info.protocols == 2u);
    board_radio_caps_of(BOARD_RADIO_CC1101, &caps);
    os_rf_info_from_caps(BOARD_RADIO_CC1101, &caps, &info);
    CHECK("cc1101 info", info.modes == OS_RF_PACKET && info.band_count == 3 && info.on_accessory &&
                             !info.pauses_mesh && info.bands[1].lo_hz == 387000000u &&
                             info.os_chip == OS_CHIP_CC1101);
}

int main(void)
{
    ring_tests();
    check_tests();
    if (s_fail) {
        printf("os_rf: %d failed\n", s_fail);
        return 1;
    }
    printf("os_rf: ok\n");
    return 0;
}
