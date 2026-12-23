/*
 * board_radio_calc.c against values worked out elsewhere: TI SmartRF Studio's
 * CC1101 register sets (26 MHz crystal) and the register sets the radio API was measured with on
 * the boards (docs/RADIO.md) -- written down from those sessions, not from
 * this code's output.
 */
#include <stdio.h>
#include <string.h>

#include "board_radio_calc.h"

static int s_fail;

#define CHECK_EQ(what, got, want)                                                                        \
    do {                                                                                                 \
        const long long g_ = (long long)(got), w_ = (long long)(want);                                   \
        if (g_ != w_) {                                                                                  \
            printf("FAIL %s: got %lld (0x%llX), want %lld (0x%llX)\n", what, g_, (unsigned long long)g_, \
                w_, (unsigned long long)w_);                                                             \
            s_fail++;                                                                                    \
        }                                                                                                \
    } while (0)

static void drate(uint32_t bitrate, uint8_t want_e, uint8_t want_m)
{
    uint8_t e = 0, m = 0;
    board_radio_cc1101_drate(bitrate, &e, &m);
    char what[64];
    snprintf(what, sizeof what, "drate %lu E", (unsigned long)bitrate);
    CHECK_EQ(what, e, want_e);
    snprintf(what, sizeof what, "drate %lu M", (unsigned long)bitrate);
    CHECK_EQ(what, m, want_m);
}

static uint8_t reg_of(uint8_t regs[][2], size_t n, uint8_t addr)
{
    for (size_t i = 0; i < n; i++) {
        if (regs[i][0] == addr) {
            return regs[i][1];
        }
    }
    printf("FAIL register 0x%02X not written\n", addr);
    s_fail++;
    return 0;
}

int main(void)
{
    /* SmartRF Studio: MDMCFG4 low nibble (DRATE_E) and MDMCFG3 (DRATE_M). */
    drate(1200, 5, 0x83);
    drate(4800, 7, 0x83);
    drate(38400, 10, 0x83);
    drate(100000, 11, 0xF8);
    /* 504 * 2^11 * 26 MHz / 2^28 = 99 975.6 bps, the rate the LR2021 had to
     * be set to to hear this CC1101. */
    CHECK_EQ("drate 0x0B/0xF8 in bps", board_radio_cc1101_drate_hz(11, 0xF8), 99976);

    /* SmartRF Studio's deviations: 20.63 kHz (0x35); the measured 50.78 kHz
     * (0x50) and 2.38 kHz (0x04). */
    CHECK_EQ("deviatn 20000", board_radio_cc1101_deviatn(20000), 0x35);
    CHECK_EQ("deviatn 50000", board_radio_cc1101_deviatn(50000), 0x50);
    CHECK_EQ("deviatn 2400", board_radio_cc1101_deviatn(2400), 0x04);
    CHECK_EQ("deviatn 0x50 in Hz", board_radio_cc1101_deviatn_hz(0x50), 50781);

    /* Filters: 812 kHz is 0x0, SmartRF's 100 kHz at 38.4 kbps is 0xC, the
     * measured 325 kHz 0x5 and 58 kHz 0xF. */
    CHECK_EQ("chanbw 812500", board_radio_cc1101_chanbw(812500), 0x0);
    CHECK_EQ("chanbw 100000", board_radio_cc1101_chanbw(100000), 0xC);
    CHECK_EQ("chanbw 300000", board_radio_cc1101_chanbw(300000), 0x5);
    CHECK_EQ("chanbw 23600", board_radio_cc1101_chanbw(23600), 0xF);
    CHECK_EQ("chanbw 0x5 in Hz", board_radio_cc1101_chanbw_hz(0x5), 325000);

    /* The automatic filter, and the LR2021 filters it led to on the boards:
     * 307 kHz (0x21) for 100 kbps +-50 kHz, 24 kHz (0x1D) for 4.8 kbps
     * +-2.4 kHz. */
    CHECK_EQ("auto bw 100k", board_radio_auto_bw(100000, 50000), 300000);
    CHECK_EQ("auto bw 4k8", board_radio_auto_bw(4800, 2400), 23600);
    uint32_t hz = 0;
    CHECK_EQ("lr bw 300000", board_radio_lr2021_bw(300000, &hz), 0x21);
    CHECK_EQ("lr bw 300000 Hz", hz, 307000);
    CHECK_EQ("lr bw 23600", board_radio_lr2021_bw(23600, &hz), 0x1D);
    CHECK_EQ("lr bw 1 Hz", board_radio_lr2021_bw(1, &hz), 0xE7);
    CHECK_EQ("lr bw 10 MHz", board_radio_lr2021_bw(10000000, &hz), 0x00);

    board_radio_rx_cfg_t c = {0};
    c.kind = BOARD_RADIO_RX_PACKET;
    c.sync[0] = 0x54;
    c.sync[1] = 0x3D;
    c.sync_bits = 16;
    uint8_t lr[8];
    board_radio_lr2021_sync(&c, lr);
    const uint8_t want_lr[8] = {0, 0, 0, 0, 0, 0, 0x54, 0x3D};
    CHECK_EQ("lr sync", memcmp(lr, want_lr, 8), 0);

    /* The two CC1101 register sets the boards were measured with. */
    uint8_t regs[BOARD_RADIO_CC1101_REGS_MAX][2];
    c.mod = BOARD_RADIO_MOD_FSK;
    c.bitrate = 100000;
    c.deviation_hz = 50000;
    c.length = 255;
    size_t n = board_radio_cc1101_regs(&c, regs, BOARD_RADIO_CC1101_REGS_MAX);
    CHECK_EQ("t1 FSCTRL1", reg_of(regs, n, 0x0B), 0x08);
    CHECK_EQ("t1 MDMCFG4", reg_of(regs, n, 0x10), 0x5B);
    CHECK_EQ("t1 MDMCFG3", reg_of(regs, n, 0x11), 0xF8);
    CHECK_EQ("t1 MDMCFG2", reg_of(regs, n, 0x12), 0x02);
    CHECK_EQ("t1 DEVIATN", reg_of(regs, n, 0x15), 0x50);
    CHECK_EQ("t1 FOCCFG", reg_of(regs, n, 0x19), 0x1D);
    CHECK_EQ("t1 BSCFG", reg_of(regs, n, 0x1A), 0x1E);
    CHECK_EQ("t1 AGCCTRL2", reg_of(regs, n, 0x1B), 0xC7);
    CHECK_EQ("t1 SYNC1", reg_of(regs, n, 0x04), 0x54);
    CHECK_EQ("t1 SYNC0", reg_of(regs, n, 0x05), 0x3D);
    CHECK_EQ("t1 PKTLEN", reg_of(regs, n, 0x06), 255);
    CHECK_EQ("t1 PKTCTRL0", reg_of(regs, n, 0x08), 0x00);

    c.mod = BOARD_RADIO_MOD_GFSK_BT05;
    c.bitrate = 4800;
    c.deviation_hz = 2400;
    n = board_radio_cc1101_regs(&c, regs, BOARD_RADIO_CC1101_REGS_MAX);
    CHECK_EQ("rs41 FSCTRL1", reg_of(regs, n, 0x0B), 0x06);
    CHECK_EQ("rs41 MDMCFG4", reg_of(regs, n, 0x10), 0xF7);
    CHECK_EQ("rs41 MDMCFG3", reg_of(regs, n, 0x11), 0x83);
    CHECK_EQ("rs41 MDMCFG2", reg_of(regs, n, 0x12), 0x12);
    CHECK_EQ("rs41 DEVIATN", reg_of(regs, n, 0x15), 0x04);
    CHECK_EQ("rs41 FOCCFG", reg_of(regs, n, 0x19), 0x16);
    CHECK_EQ("rs41 BSCFG", reg_of(regs, n, 0x1A), 0x6E);
    CHECK_EQ("rs41 AGCCTRL0", reg_of(regs, n, 0x1D), 0x91);
    CHECK_EQ("regs too small", board_radio_cc1101_regs(&c, regs, 3), 0);

    board_radio_caps_t caps;
    CHECK_EQ("caps none", board_radio_caps_of(BOARD_RADIO_NONE, &caps), 0);
    CHECK_EQ("caps cc1101", board_radio_caps_of(BOARD_RADIO_CC1101, &caps), 1);
    CHECK_EQ("cc1101 sync", caps.sync_bits_max, 16);

    /* LoRa. LDRO as Semtech's drivers have it: SF11 and SF12 at 125 kHz,
     * SF12 at 250 kHz, none at 500 kHz. */
    CHECK_EQ("ldro sf10 125k", board_radio_lora_ldro(10, 125000), 0);
    CHECK_EQ("ldro sf11 125k", board_radio_lora_ldro(11, 125000), 1);
    CHECK_EQ("ldro sf12 125k", board_radio_lora_ldro(12, 125000), 1);
    CHECK_EQ("ldro sf11 250k", board_radio_lora_ldro(11, 250000), 0);
    CHECK_EQ("ldro sf12 250k", board_radio_lora_ldro(12, 250000), 1);
    CHECK_EQ("ldro sf12 500k", board_radio_lora_ldro(12, 500000), 0);
    uint8_t sfs[8];
    CHECK_EQ("sf list", board_radio_lora_sf_list((1u << 12) | (1u << 9) | (1u << 10), sfs), 3);
    CHECK_EQ("sf list lowest first", sfs[0] == 9 && sfs[1] == 10 && sfs[2] == 12, 1);
    /* The bits the LR2021 gave on air: 1 the main detector, 2, 4 and 8 the
     * side ones. */
    CHECK_EQ("detector main", board_radio_lora_detector_sf(sfs, 3, 0x01), 9);
    CHECK_EQ("detector side 2", board_radio_lora_detector_sf(sfs, 3, 0x04), 12);
    CHECK_EQ("detector none", board_radio_lora_detector_sf(sfs, 3, 0x08), 0);
    /* Read on the board from an SX1262 sending 4/5, 4/6, 4/7, 4/8 in turn:
     * the status said 1, 3, 3, 7. */
    CHECK_EQ("rate 4/5", board_radio_lora_lr_cr(1), 5);
    CHECK_EQ("rate 4/6 after 4/5", board_radio_lora_lr_cr(3), 0);
    CHECK_EQ("rate after all", board_radio_lora_lr_cr(7), 0);
    CHECK_EQ("rate 4/8 alone", board_radio_lora_lr_cr(4), 8);

    if (s_fail) {
        printf("board_radio_calc: %d failed\n", s_fail);
        return 1;
    }
    printf("board_radio_calc: ok\n");
    return 0;
}
