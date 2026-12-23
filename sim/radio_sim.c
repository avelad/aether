/*
 * The simulator's stand-in for board_radio.cpp: the radios the simulated board
 * has (its LoRa chip, which AETHER_SIM_LORA picks, and the CC1101 while the
 * keyboard is attached), each with its real caps (board_radio_calc.c), and a
 * synthetic air.
 *
 * Each chip receives on its own, so two sessions run at once as on a board.
 *
 * FRAME wM-Bus hears a meter every two seconds, in turn from a set: a
 * made-up water meter (Kamstrup's manufacturer code, id 12345678, a volume
 * register that counts up) and telegrams from wmbusmeters' public test suite
 * (GPL-3) -- a Techem Compact V, a plain OMS water meter, AES mode 5 and
 * mode 7 frames and an ELL-encrypted Kamstrup -- so an app sees each layout
 * and each kind of encryption. Every fifth frame has a bad CRC in its second
 * block, so an app's filter has something to throw away. A PACKET receiver
 * waiting for 0x543D -- what os_rf sets up for wM-Bus on the SX1262 and the
 * CC1101 -- hears the same meters on the wire, C1 format A and T1 in turn,
 * for os_rf's decoder (255 bytes at 100 kbps after 0x543D is taken to be
 * that). Any other PACKET hears `length` pseudo-random bytes every three
 * seconds (AETHER_SIM_RF_MS sets another period) -- what a short sync word
 * catches out of noise, which the boards do too (docs/RADIO.md).
 *
 * LORA hears made-up packets every three seconds, by its sync word: 0x12 on
 * 70 cm, LoRa-APRS stations around Madrid under N0CALL and a voice repeater
 * announced by a third party; 0x34, LoRaWAN -- a network's replies with the
 * IQ inverted, devices' uplinks and a join without. Every seventh fails its
 * CRC. The spreading factor is each of those asked for in turn.
 */
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "board.h"
#include "board_radio.h"
#include "board_radio_calc.h"
#include "board_sim.h"
#include "esp_timer.h"
#include "os_rf_wmbus.h"

typedef struct {
    bool on;
    board_radio_rx_cfg_t cfg;
    int64_t next_us;
    uint32_t seq;
    uint8_t buf[512];
    int32_t runs[1024];
} sim_rx_t;

static sim_rx_t s_rx[4]; /* by board_radio_chip_t */

size_t board_radio_list(board_radio_chip_t *out, size_t max)
{
    size_t n = 0;
    const board_radio_chip_t all[] = {BOARD_RADIO_LR2021, BOARD_RADIO_SX1262, BOARD_RADIO_CC1101};
    for (size_t i = 0; i < sizeof all / sizeof all[0] && n < max; i++) {
        if (board_radio_present(all[i])) {
            out[n++] = all[i];
        }
    }
    return n;
}

bool board_radio_present(board_radio_chip_t chip)
{
    switch (chip) {
    case BOARD_RADIO_LR2021:
        return board_lora_kind() == BOARD_LORA_LR2021;
    case BOARD_RADIO_SX1262:
        return board_lora_kind() == BOARD_LORA_SX1262;
    case BOARD_RADIO_CC1101:
        return board_keyboard_present();
    default:
        return false;
    }
}

bool board_radio_caps(board_radio_chip_t chip, board_radio_caps_t *out)
{
    return board_radio_caps_of(chip, out);
}

board_radio_err_t board_radio_rx_start(board_radio_chip_t chip, const board_radio_rx_cfg_t *cfg,
    volatile bool *cancel)
{
    (void)cancel;
    if ((unsigned)chip >= 4 || !board_radio_present(chip)) {
        return BOARD_RADIO_E_GONE;
    }
    sim_rx_t *r = &s_rx[chip];
    if (r->on) {
        return BOARD_RADIO_E_BUSY;
    }
    r->on = true;
    r->cfg = *cfg;
    r->next_us = esp_timer_get_time() + 500000;
    return BOARD_RADIO_OK;
}

/* wmbusmeters' test telegrams, from their L field: a Techem Compact V
 * (compact5.xmq), a Sensus iPERL (iperl.xmq), an Apator in AES mode 5 under
 * the all-zero key and a Kamstrup under ELL AES-CTR
 * (simulations/serial_aes.msg), a Diehl mode 7 behind an AFL with a CMAC
 * (xeeny.xmq), a Diehl Aerius with dates (aerius.xmq), and Techem's own
 * layouts: a Vario 4.5.1 (vario451.xmq), an FHKV data III heat cost
 * allocator (fhkvdataiii.xmq), an MK Radio 3 (mkradio3.xmq) and a TSD2 smoke
 * detector (tsd2.xmq); and other makers' own: a Diehl Izar (izarv2.xmq) and
 * an Apator E-ITN 40 (apatoreitn40.xmq); and OMS records: a Techem FHKV
 * data IV with a compact profile of months (fhkvdataiv.xmq, its data sent
 * decrypted here), a Carlo Gavazzi EM24 with reactive energy and error
 * flags (em24.xmq) and an electricity meter with two tariffs behind a XEEny
 * converter (xeeny.xmq); and a Kamstrup heat meter's compact frame, then
 * the full one that says what its values are (kamheat.xmq), and another
 * whose full one never comes (made up from it). */
static const char *const SIM_TELEGRAMS[] = {
    "3d446850221471414543a100ff32406002c8cd0000019f81071f68e001072c0c9106642075B5a6ac6ad229e993376aa7d10e1e5c60"
    "c1050000000056fed3",
    "1E44AE4C9956341268077A360010002F2F0413181E0000023B00002F2F2F2F",
    "6e4401068888888805077a85006085bc2630713819512eb4cd87fba554fb43f67cf9654a68ee8e194088160df752e716238292e8af"
    "1ac20986202ee561d743602466915e42f1105d9c6782a54504e4f099e65a7656b930c73a30775122d2fdf074b5035cfaa7e0050bf32"
    "faae03a77",
    "4344A560190000000237_8C2080900F002C25265B0000F1D5D79F_DD106B1B7A8020200710671E3B8F9E17_67A5D00A8105A70B6E7134"
    "88867AE396_3AA200536119DEBF3C7B",
    "2A442D2C998734761B168D2091D37CAC21E1D68CDAFFCD3DC452BD802913FF7B1706CA9E355D6C2701CC24",
    "2E44A5119870659930037A060020052F2F0C933E842784060A3B00000A5A5901C4016D3B37DF2CCC01933E24032606",
    "374468506549235827C3A2129F25383300A8622600008200800A2AF862115175552877A36F26C9AB1CB24400000004000000000004908002",
    "34446850226677116980A0119F27020480048300C408F709143C003D341A2B0B2A0707000000000000062D114457563D71A1850000",
    "2F446850313233347462A2069F255900B029310000000306060906030609070606050509050505050407040605070500",
    "294468506935639176F0A0009F2782290060822900000401D6311AF93E1BF93E008DC3009ED4000FE500",
    "1944304C72242421D401A2013D4013DD8B46A4999C1293E582CC",
    "40440106139901000908A00000A10081016B013F00A2004E00000000000000000000000000000018001E0007007800100002002F01C7"
    "00000000002D3006000000",
    "4E4468507620541494087AAD0040052F2F036E020000436E190000426C9F2C83046E00000082046C7F2A8D04EE1F1E72FE00000000"
    "0000000000000000000000000000000000000000030016002F2F",
    "35442D2C6666666633028D2070806A0520B4D3780405F208000004FB82753F00000004853C0000000004FB82F53CCA01000001FD17"
    "22",
    "6B44A5603412000002378C204C900F002C251F0000006F8C1E004B23AED47234127060791611024CA04007102F2F070378AA0A0000"
    "00000087100378AA0A000000000087200300000000000000000274830301671603FD0F0006010D7F07004106218001122F2F2F2F2F"
    "2F2F",
    "25442D2C46464646300C8D20D3E2EB60212B6D79E26DCD65C51000921000152B05BE2B0C0000",
    "2E442D2C46464646300C8D207A70EA6021B1C178030FC51000430F9210000314072B05426CBE2B022D0C0001FF2100",
    "1C442D2C47474747300A790000CD65C51000921000152B05BE2B0C0000",
};
#define SIM_METERS (1u + sizeof SIM_TELEGRAMS / sizeof SIM_TELEGRAMS[0])

static int nibble(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

/* A telegram's bytes after its L field. */
static uint16_t telegram(const char *hex, uint8_t *f)
{
    uint16_t n = 0;
    bool l_seen = false;
    for (const char *p = hex; p[0] && p[1];) {
        const int hi = nibble(p[0]);
        if (hi < 0) {
            p++;
            continue;
        }
        const uint8_t b = (uint8_t)(hi << 4 | nibble(p[1]));
        p += 2;
        if (l_seen) {
            f[n++] = b;
        }
        l_seen = true;
    }
    return n;
}

/* The frame from its C field, as the LR2021's modem hands it over. */
static uint16_t wmbus_frame(uint8_t *f, uint32_t seq)
{
    if (seq % SIM_METERS != 0) {
        return telegram(SIM_TELEGRAMS[seq % SIM_METERS - 1], f);
    }
    const uint32_t litres = 123456u + seq * 7u;
    const uint8_t v[] = {
        0x44,                   /* C: SND_NR */
        0x2D, 0x2C,             /* M: KAM */
        0x78, 0x56, 0x34, 0x12, /* A: id 12345678 */
        0x1B, 0x16,             /* version, cold water */
        0x78,                   /* CI: no header */
        0x04, 0x13,             /* 32-bit integer, volume in litres */
        (uint8_t)litres, (uint8_t)(litres >> 8), (uint8_t)(litres >> 16), (uint8_t)(litres >> 24),
    };
    memcpy(f, v, sizeof v);
    return (uint16_t)sizeof v;
}

bool board_sim_wmbus_ours(const uint8_t *f, size_t n)
{
    uint8_t want[256];
    for (uint32_t i = 0; i < SIM_METERS; i++) {
        const uint16_t len = wmbus_frame(want, i);
        /* The made-up meter's register counts: its header is what it is. */
        const size_t same = i == 0 ? 12 : len;
        if (n == len && memcmp(f, want, same) == 0) {
            return true;
        }
    }
    return false;
}

/* The frame on the wire in format A: L, then blocks of 10 and 16 bytes,
 * each with its CRC (EN 13757-4). */
static size_t wmbus_wire(const uint8_t *frame, size_t n, uint8_t *w)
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

/* 3-of-6, high nibble first, as T1 sends it. */
static void three_of_six(const uint8_t *in, size_t n, uint8_t *out)
{
    static const uint8_t code[16] = {
        0x16, 0x0D, 0x0E, 0x0B, 0x1C, 0x19, 0x1A, 0x13, 0x2C, 0x25, 0x26, 0x23, 0x34, 0x31, 0x32, 0x29,
    };
    uint32_t acc = 0;
    int bits = 0;
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        acc = (acc << 12) | ((uint32_t)code[in[i] >> 4] << 6) | code[in[i] & 0xFu];
        bits += 12;
        while (bits >= 8) {
            out[o++] = (uint8_t)(acc >> (bits - 8));
            bits -= 8;
        }
    }
    if (bits) {
        out[o] = (uint8_t)(acc << (8 - bits));
    }
}

/* PULSES: noise at the floor every poll, and every few seconds a Nexus-TH
 * weather sensor at -60 dBm as rtl_433's nexus.c describes it: 36 bits, each
 * a 500 us pulse then a 1000 us (0) or 2000 us (1) gap, ten repeats behind a
 * 4000 us sync gap. ID 0xA3, battery good, channel 2, 21.4 C, 58 %. */
static uint32_t nexus_runs(int32_t *out, uint32_t seq)
{
    const uint64_t bits = (0xA3ull << 28) | (0x9ull << 24) | (0x0D6ull << 12) | (0xFull << 8) |
                          (uint64_t)(58u + seq % 3u);
    uint32_t n = 0;
    for (int rep = 0; rep < 10; rep++) {
        out[n++] = 500;
        out[n++] = -4000;
        for (int b = 35; b >= 0; b--) {
            out[n++] = 500;
            out[n++] = (bits >> b) & 1u ? -2000 : -1000;
        }
    }
    out[n++] = 500;
    out[n++] = -20000;
    return n;
}

static void pulses_poll(sim_rx_t *r, int64_t now, board_radio_sink sink, void *ctx)
{
    board_radio_packet_t p = {0};
    p.t_us = now;
    p.data = (const uint8_t *)r->runs;
    /* What an open slicer makes of no carrier: short runs at random. */
    uint32_t x = 0x9E3779B9u * (r->seq + 7u);
    uint32_t n = 0;
    for (; n < 24; n++) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        const int32_t us = (int32_t)(20u + x % 180u);
        r->runs[n] = n % 2u ? -us : us;
    }
    p.len = (uint16_t)(n * sizeof(int32_t));
    p.rssi_x2 = (int16_t)(-2 * (112 + (int)(r->seq % 4u)));
    r->seq++;
    sink(&p, ctx);
    if (now < r->next_us || r->cfg.pulse_mod != BOARD_RADIO_PULSE_OOK) {
        return;
    }
    n = nexus_runs(r->runs, r->seq);
    p.len = (uint16_t)(n * sizeof(int32_t));
    p.rssi_x2 = -120;
    sink(&p, ctx);
    const char *ms = getenv("AETHER_SIM_RF_MS");
    r->next_us = now + (ms ? atoi(ms) : 4000) * 1000LL;
}

/* Position, status, weather, object and telemetry as APRS 1.0.1 writes them. */
static const char *const SIM_APRS[] = {
    "N0CALL-7>APLRT1,N0CALL-10*:!4025.87N/00340.29W>210/026/A=002188En ruta, QRV 145.500",
    "N0CALL-10>APLRG1,WIDE1-1:=4026.20N/00343.70W#LoRa digi Batt=4.12V",
    "N0CALL-13>APLRW1,WIDE1-1:!4025.00N/00341.00W_220/004g005t047r000p000P000h50b10132",
    "N0CALL-10>APLRG1,N0CALL-10*:}N0CALL-3>APDG01,TCPIP,N0CALL-10*:;REP-DEMO *230824z4026.10ND00342.00WaRNG0001/A=000010 "
    "70cm Voice (D-Star) 438.20000MHz -7.6000MHz",
    "N0CALL-9>APLRT1,WIDE1-1:!4024.40N/00342.60W[A pie",
    "N0CALL-10>APLRG1:;145.600-R*230824z4027.00N/00346.00Wr145.600MHz T088 -060 R40k",
    "N0CALL-9>APLRT1,WIDE1-1:>Escuchando en el parque",
    "Not a packet", /* and the eighth: one in seven comes damaged, never always the same */
};

/* From the MHDR on; the MICs are made up. */
static const char *const SIM_LW_DOWN[] = {
    "602B1A012680B404029C41E70D52A836110B7F20C34D9E015A6C11", /* 26011A2B, port 2 */
    "60714C04E0A31900 06 0801 5DC27A90",                      /* E0044C71, DevStatusReq, RXTimingSetupReq */
    "6005903B00880007 020C03 0350FF0001 11223344",            /* 003B9005, LinkCheckAns, LinkADRReq */
    "60905E01268011000199AABBCCDDEE01020304",                 /* 26015E90 */
    "A308E2197C41F088550A1B2C3D4E5F",                         /* reserved bits set: noise, or not LoRaWAN */
};
static const char *const SIM_LW_UP[] = {
    "40D0770B26802A010A6F13B8C49920E1447A3355",               /* 260B77D0, port 10 */
    "000100000000C0FEFF039FC0FFFEC0FEFF4D2AA1B2C3D4",         /* a join request */
    "40905E0126811000 02 02 AABBCCDD 55667788",               /* 26015E90, LinkCheckReq */
};

static uint16_t hex_bytes(const char *hex, uint8_t *out)
{
    uint16_t n = 0;
    for (const char *p = hex; p[0] && p[1];) {
        if (nibble(p[0]) < 0) {
            p++;
            continue;
        }
        out[n++] = (uint8_t)(nibble(p[0]) << 4 | nibble(p[1]));
        p += 2;
    }
    return n;
}

static void lora_packet(sim_rx_t *r, board_radio_packet_t *p)
{
    uint8_t sfs[8];
    const size_t k = board_radio_lora_sf_list(r->cfg.lora_sfs, sfs);
    const uint32_t seq = r->seq;
    p->lora_sf = sfs[seq % k];
    p->lora_cr = 5;
    p->snr_x4 = (int8_t)(20 - (int)(seq % 16u) * 5);
    p->rssi_x2 = (int16_t)(-2 * (100 + (int)(seq % 25u)));
    p->lora_crc = !r->cfg.lora_invert_iq;
    if (seq % 7u == 6u) {
        p->lora_bad = true;
        p->data = NULL;
        return;
    }
    if (r->cfg.sync[0] == 0x12) {
        const char *t = SIM_APRS[seq % (sizeof SIM_APRS / sizeof SIM_APRS[0])];
        r->buf[0] = '<';
        r->buf[1] = 0xFF;
        r->buf[2] = 0x01;
        const size_t n = strlen(t);
        memcpy(r->buf + 3, t, n);
        p->len = (uint16_t)(n + 3);
    } else if (r->cfg.lora_invert_iq) {
        p->len = hex_bytes(SIM_LW_DOWN[seq % (sizeof SIM_LW_DOWN / sizeof SIM_LW_DOWN[0])], r->buf);
    } else {
        p->len = hex_bytes(SIM_LW_UP[seq % (sizeof SIM_LW_UP / sizeof SIM_LW_UP[0])], r->buf);
    }
}

static int64_t sim_period_us(int def_ms)
{
    const char *ms = getenv("AETHER_SIM_RF_MS");
    return (ms ? atoi(ms) : def_ms) * 1000LL;
}

bool board_radio_receiving(board_radio_chip_t chip)
{
    return (unsigned)chip < 4 && s_rx[chip].on;
}

static bool wmbus_sync(const board_radio_rx_cfg_t *c)
{
    return c->kind == BOARD_RADIO_RX_PACKET && c->sync_bits == 16 && c->sync[0] == 0x54 && c->sync[1] == 0x3D &&
           c->length == 255 && c->bitrate == 100000u;
}

board_radio_err_t board_radio_rx_poll(board_radio_chip_t chip, board_radio_sink sink, void *ctx)
{
    if ((unsigned)chip >= 4 || !s_rx[chip].on) {
        return BOARD_RADIO_E_GONE;
    }
    if (chip == BOARD_RADIO_CC1101 && !board_keyboard_present()) {
        return BOARD_RADIO_E_GONE;
    }
    sim_rx_t *r = &s_rx[chip];
    const int64_t now = esp_timer_get_time();
    if (r->cfg.kind == BOARD_RADIO_RX_PULSES) {
        pulses_poll(r, now, sink, ctx);
        return BOARD_RADIO_OK;
    }
    if (now < r->next_us) {
        return BOARD_RADIO_OK;
    }
    board_radio_packet_t p = {0};
    p.data = r->buf;
    p.t_us = now;
    p.rssi_x2 = (int16_t)(-2 * (78 + (int)(r->seq % 9u)));
    p.lqi = (uint8_t)(30u + r->seq % 12u);
    if (r->cfg.kind == BOARD_RADIO_RX_WMBUS) {
        p.len = wmbus_frame(r->buf, r->seq);
        p.crc_bad = r->seq % 5u == 4u ? 0x2u : 0u;
        r->next_us = now + 2000000;
    } else if (wmbus_sync(&r->cfg)) {
        uint8_t frame[256];
        uint8_t wire[300];
        const uint16_t fn = wmbus_frame(frame, r->seq);
        const size_t wn = wmbus_wire(frame, fn, wire);
        if (r->seq % 5u == 4u) {
            /* The second block's CRC fails: its first byte, after the
             * block's data (L + fn bytes, 10 of them in block 0). */
            const size_t data1 = fn + 1u - 10u < 16u ? fn + 1u - 10u : 16u;
            wire[12 + data1] ^= 0x40;
        }
        memset(r->buf, 0x55, r->cfg.length);
        if (r->seq % 2u == 0) {
            r->buf[0] = 0x54;
            r->buf[1] = 0xCD;
            memcpy(r->buf + 2, wire, wn);
        } else {
            three_of_six(wire, wn, r->buf);
        }
        p.len = r->cfg.length;
        r->next_us = now + 2000000;
    } else if (r->cfg.kind == BOARD_RADIO_RX_LORA) {
        lora_packet(r, &p);
        r->next_us = now + sim_period_us(3000);
    } else {
        uint32_t x = 0x9E3779B9u * (r->seq + 1u);
        for (uint16_t i = 0; i < r->cfg.length; i++) {
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            r->buf[i] = (uint8_t)x;
        }
        p.len = r->cfg.length;
        p.rssi_x2 = -190;
        p.lqi = 0;
        r->next_us = now + sim_period_us(3000);
    }
    r->seq++;
    sink(&p, ctx);
    return BOARD_RADIO_OK;
}

void board_radio_rx_stop(board_radio_chip_t chip)
{
    if ((unsigned)chip < 4) {
        s_rx[chip].on = false;
    }
}
