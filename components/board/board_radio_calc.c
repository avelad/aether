/*
 * board_radio_calc.h: the numbers behind each chip's receiver. Plain C, tested
 * on the host (test/host/test_board_radio_calc.c).
 */
#include "board_radio_calc.h"

#include <string.h>

#include "lr20xx_radio_fsk_common_types.h"

/* --- caps --------------------------------------------------------------------
 *
 * Bands and rates are the datasheets'. packet_max and bitrate_tol_ppm are the
 * measured ones (docs/RADIO.md): the LR2021 drained 512 bytes after the sync
 * word without its FIFO passing 19; the SX1262 and the CC1101 stop at 255.
 * The tolerance is the transmitter rate error a 255-byte packet survived: the
 * SX1262 took +-2 %, the CC1101 -2..+4 % with its bit synchroniser opened to
 * +-6.25 %, and the LR2021's FSK packet engine already corrupts past byte ~100
 * at 250 ppm, so it gets 0: give it the transmitter's real rate.
 *
 * PULSES: the CC1101's GDO0 is a real pin, timed by the RMT at 1 us, in OOK
 * or FSK. The LR2021 slices its OOK envelope on its own CPU at 125 kS/s (8 us
 * a sample), and the P4 slices its FSK from the 250 kS/s stream (4 us a sample,
 * 16 us at narrow deviations: board_lora_fsk.h). The SX1262 has no OOK
 * demodulator and its envelope is its RSSI, read by the P4 every ~83 us
 * (board_sx1262_ook.cpp); its FSK goes through the LR2021's slicer, at the same
 * 4 and 16 us.
 *
 * LORA: SF5 to SF12 on both chips. The LR2021 has a main detector and three
 * side ones on the same bandwidth. The bandwidths are the ones the two chips
 * share, and the SX1262's narrower four. */
#define LORA_SFS 0x1FE0u /* SF5..SF12 */
static const board_radio_caps_t kLr2021 = {
    .name = "LR2021",
    .band_count = 1,
    .band_lo = {150000000u},
    .band_hi = {960000000u},
    .mods = (1u << BOARD_RADIO_MOD_FSK) | (1u << BOARD_RADIO_MOD_GFSK_BT05) | (1u << BOARD_RADIO_MOD_GFSK_BT10),
    .bitrate_min = 600u,
    .bitrate_max = 300000u,
    .deviation_max = 200000u,
    .bw_max = 3076000u,
    .packet_max = 512u,
    .sync_bits_min = 8u,
    .sync_bits_max = 64u,
    .bitrate_tol_ppm = 0u,
    .wmbus = true,
    .pauses_mesh = true,
    .on_accessory = false,
    .pulse_mods = (1u << BOARD_RADIO_PULSE_OOK) | (1u << BOARD_RADIO_PULSE_FSK),
    .pulse_res_us = 8u,
    .lora_sfs = LORA_SFS,
    .lora_sf_count = 4u,
    .lora_bw_count = 6u,
    .lora_bw_hz = {31250u, 41670u, 62500u, 125000u, 250000u, 500000u},
    .iq = true,
};

static const board_radio_caps_t kSx1262 = {
    .name = "SX1262",
    .band_count = 1,
    .band_lo = {150000000u},
    .band_hi = {960000000u},
    .mods = (1u << BOARD_RADIO_MOD_FSK) | (1u << BOARD_RADIO_MOD_GFSK_BT05) | (1u << BOARD_RADIO_MOD_GFSK_BT10),
    .bitrate_min = 600u,
    .bitrate_max = 300000u,
    .deviation_max = 200000u,
    .bw_max = 467000u,
    .packet_max = 255u,
    .sync_bits_min = 8u,
    .sync_bits_max = 64u,
    .bitrate_tol_ppm = 20000u,
    .wmbus = false,
    .pauses_mesh = true,
    .on_accessory = false,
    .pulse_mods = (1u << BOARD_RADIO_PULSE_OOK) | (1u << BOARD_RADIO_PULSE_FSK),
    .pulse_res_us = 83u,
    .lora_sfs = LORA_SFS,
    .lora_sf_count = 1u,
    .lora_bw_count = 10u,
    .lora_bw_hz = {7810u, 10420u, 15630u, 20830u, 31250u, 41670u, 62500u, 125000u, 250000u, 500000u},
};

/* The CC1101's sync word is 16 bits (its 32-bit mode is the same word twice)
 * and its GFSK has one shape, BT 0.5. */
static const board_radio_caps_t kCc1101 = {
    .name = "CC1101",
    .band_count = 3,
    .band_lo = {300000000u, 387000000u, 779000000u},
    .band_hi = {348000000u, 464000000u, 928000000u},
    .mods = (1u << BOARD_RADIO_MOD_FSK) | (1u << BOARD_RADIO_MOD_GFSK_BT05),
    .bitrate_min = 600u,
    .bitrate_max = 250000u,
    .deviation_max = 380859u,
    .bw_max = 812500u,
    .packet_max = 255u,
    .sync_bits_min = 16u,
    .sync_bits_max = 16u,
    .bitrate_tol_ppm = 20000u,
    .wmbus = false,
    .pauses_mesh = false,
    .on_accessory = true,
    .pulse_mods = (1u << BOARD_RADIO_PULSE_OOK) | (1u << BOARD_RADIO_PULSE_FSK),
    .pulse_res_us = 1u,
};

bool board_radio_caps_of(board_radio_chip_t chip, board_radio_caps_t *out)
{
    const board_radio_caps_t *c = NULL;
    switch (chip) {
    case BOARD_RADIO_LR2021:
        c = &kLr2021;
        break;
    case BOARD_RADIO_SX1262:
        c = &kSx1262;
        break;
    case BOARD_RADIO_CC1101:
        c = &kCc1101;
        break;
    default:
        break;
    }
    if (!c) {
        return false;
    }
    *out = *c;
    return true;
}

uint32_t board_radio_auto_bw(uint32_t bitrate, uint32_t deviation_hz)
{
    const uint64_t carson = 2ull * deviation_hz + bitrate;
    const uint64_t wide = carson * 3u / 2u;
    const uint64_t floor = carson + 14000u;
    const uint64_t bw = wide > floor ? wide : floor;
    return bw > UINT32_MAX ? UINT32_MAX : (uint32_t)bw;
}

/* --- LoRa -------------------------------------------------------------------- */

bool board_radio_lora_ldro(uint8_t sf, uint32_t bw_hz)
{
    return bw_hz && ((uint64_t)1000000u << sf) / bw_hz > 16000u;
}

size_t board_radio_lora_sf_list(uint16_t mask, uint8_t out[8])
{
    size_t n = 0;
    for (uint8_t sf = 0; sf < 16 && n < 8; sf++) {
        if (mask & (1u << sf)) {
            out[n++] = sf;
        }
    }
    return n;
}

bool board_radio_lora_sfs_ok(const board_radio_caps_t *caps, uint16_t mask, uint32_t bw_hz)
{
    uint8_t sfs[8];
    const size_t n = board_radio_lora_sf_list(mask, sfs);
    if (n == 0 || (mask & ~(unsigned)caps->lora_sfs) || n > caps->lora_sf_count) {
        return false;
    }
    if (n > 1 && sfs[n - 1] - sfs[0] > 4) {
        return false;
    }
    return bw_hz < 500000u || n <= (sfs[0] >= 10 ? 2u : 3u);
}

uint8_t board_radio_lora_detector_sf(const uint8_t *sfs, size_t count, uint8_t detector)
{
    for (size_t i = 0; i < count; i++) {
        if (detector & (1u << i)) {
            return sfs[i];
        }
    }
    return 0;
}

uint8_t board_radio_lora_lr_cr(uint8_t cr)
{
    return cr == 1u || cr == 2u || cr == 4u ? (uint8_t)(4u + cr) : 0u;
}

/* --- LR2021 ------------------------------------------------------------------ */

/* Every filter the chip has, narrowest first (lr20xx_radio_fsk_common_types.h). */
static const struct {
    uint32_t hz;
    uint8_t code;
} kLrBw[] = {
    {3500u, LR20XX_RADIO_FSK_COMMON_RX_BW_3_500_HZ},
    {4200u, LR20XX_RADIO_FSK_COMMON_RX_BW_4_200_HZ},
    {4300u, LR20XX_RADIO_FSK_COMMON_RX_BW_4_300_HZ},
    {4500u, LR20XX_RADIO_FSK_COMMON_RX_BW_4_500_HZ},
    {4800u, LR20XX_RADIO_FSK_COMMON_RX_BW_4_800_HZ},
    {5200u, LR20XX_RADIO_FSK_COMMON_RX_BW_5_200_HZ},
    {5600u, LR20XX_RADIO_FSK_COMMON_RX_BW_5_600_HZ},
    {5800u, LR20XX_RADIO_FSK_COMMON_RX_BW_5_800_HZ},
    {6000u, LR20XX_RADIO_FSK_COMMON_RX_BW_6_000_HZ},
    {6900u, LR20XX_RADIO_FSK_COMMON_RX_BW_6_900_HZ},
    {7400u, LR20XX_RADIO_FSK_COMMON_RX_BW_7_400_HZ},
    {8000u, LR20XX_RADIO_FSK_COMMON_RX_BW_8_000_HZ},
    {8300u, LR20XX_RADIO_FSK_COMMON_RX_BW_8_300_HZ},
    {8700u, LR20XX_RADIO_FSK_COMMON_RX_BW_8_700_HZ},
    {8900u, LR20XX_RADIO_FSK_COMMON_RX_BW_8_900_HZ},
    {9600u, LR20XX_RADIO_FSK_COMMON_RX_BW_9_600_HZ},
    {10000u, LR20XX_RADIO_FSK_COMMON_RX_BW_10_000_HZ},
    {11000u, LR20XX_RADIO_FSK_COMMON_RX_BW_11_000_HZ},
    {12000u, LR20XX_RADIO_FSK_COMMON_RX_BW_12_000_HZ},
    {13000u, LR20XX_RADIO_FSK_COMMON_RX_BW_13_000_HZ},
    {14000u, LR20XX_RADIO_FSK_COMMON_RX_BW_14_000_HZ},
    {16000u, LR20XX_RADIO_FSK_COMMON_RX_BW_16_000_HZ},
    {17000u, LR20XX_RADIO_FSK_COMMON_RX_BW_17_000_HZ},
    {19000u, LR20XX_RADIO_FSK_COMMON_RX_BW_19_000_HZ},
    {20000u, LR20XX_RADIO_FSK_COMMON_RX_BW_20_000_HZ},
    {22000u, LR20XX_RADIO_FSK_COMMON_RX_BW_22_000_HZ},
    {23000u, LR20XX_RADIO_FSK_COMMON_RX_BW_23_000_HZ},
    {24000u, LR20XX_RADIO_FSK_COMMON_RX_BW_24_000_HZ},
    {27000u, LR20XX_RADIO_FSK_COMMON_RX_BW_27_000_HZ},
    {29000u, LR20XX_RADIO_FSK_COMMON_RX_BW_29_000_HZ},
    {32000u, LR20XX_RADIO_FSK_COMMON_RX_BW_32_000_HZ},
    {33000u, LR20XX_RADIO_FSK_COMMON_RX_BW_33_000_HZ},
    {34000u, LR20XX_RADIO_FSK_COMMON_RX_BW_34_000_HZ},
    {35000u, LR20XX_RADIO_FSK_COMMON_RX_BW_35_000_HZ},
    {38000u, LR20XX_RADIO_FSK_COMMON_RX_BW_38_000_HZ},
    {41000u, LR20XX_RADIO_FSK_COMMON_RX_BW_41_000_HZ},
    {44000u, LR20XX_RADIO_FSK_COMMON_RX_BW_44_000_HZ},
    {46000u, LR20XX_RADIO_FSK_COMMON_RX_BW_46_000_HZ},
    {48000u, LR20XX_RADIO_FSK_COMMON_RX_BW_48_000_HZ},
    {55000u, LR20XX_RADIO_FSK_COMMON_RX_BW_55_000_HZ},
    {59000u, LR20XX_RADIO_FSK_COMMON_RX_BW_59_000_HZ},
    {64000u, LR20XX_RADIO_FSK_COMMON_RX_BW_64_000_HZ},
    {66000u, LR20XX_RADIO_FSK_COMMON_RX_BW_66_000_HZ},
    {69000u, LR20XX_RADIO_FSK_COMMON_RX_BW_69_000_HZ},
    {71000u, LR20XX_RADIO_FSK_COMMON_RX_BW_71_000_HZ},
    {76000u, LR20XX_RADIO_FSK_COMMON_RX_BW_76_000_HZ},
    {83000u, LR20XX_RADIO_FSK_COMMON_RX_BW_83_000_HZ},
    {89000u, LR20XX_RADIO_FSK_COMMON_RX_BW_89_000_HZ},
    {92000u, LR20XX_RADIO_FSK_COMMON_RX_BW_92_000_HZ},
    {96000u, LR20XX_RADIO_FSK_COMMON_RX_BW_96_000_HZ},
    {111000u, LR20XX_RADIO_FSK_COMMON_RX_BW_111_000_HZ},
    {119000u, LR20XX_RADIO_FSK_COMMON_RX_BW_119_000_HZ},
    {128000u, LR20XX_RADIO_FSK_COMMON_RX_BW_128_000_HZ},
    {133000u, LR20XX_RADIO_FSK_COMMON_RX_BW_133_000_HZ},
    {138000u, LR20XX_RADIO_FSK_COMMON_RX_BW_138_000_HZ},
    {142000u, LR20XX_RADIO_FSK_COMMON_RX_BW_142_000_HZ},
    {153000u, LR20XX_RADIO_FSK_COMMON_RX_BW_153_000_HZ},
    {166000u, LR20XX_RADIO_FSK_COMMON_RX_BW_166_000_HZ},
    {178000u, LR20XX_RADIO_FSK_COMMON_RX_BW_178_000_HZ},
    {185000u, LR20XX_RADIO_FSK_COMMON_RX_BW_185_000_HZ},
    {192000u, LR20XX_RADIO_FSK_COMMON_RX_BW_192_000_HZ},
    {222000u, LR20XX_RADIO_FSK_COMMON_RX_BW_222_000_HZ},
    {238000u, LR20XX_RADIO_FSK_COMMON_RX_BW_238_000_HZ},
    {256000u, LR20XX_RADIO_FSK_COMMON_RX_BW_256_000_HZ},
    {266000u, LR20XX_RADIO_FSK_COMMON_RX_BW_266_000_HZ},
    {277000u, LR20XX_RADIO_FSK_COMMON_RX_BW_277_000_HZ},
    {285000u, LR20XX_RADIO_FSK_COMMON_RX_BW_285_000_HZ},
    {307000u, LR20XX_RADIO_FSK_COMMON_RX_BW_307_000_HZ},
    {333000u, LR20XX_RADIO_FSK_COMMON_RX_BW_333_000_HZ},
    {357000u, LR20XX_RADIO_FSK_COMMON_RX_BW_357_000_HZ},
    {370000u, LR20XX_RADIO_FSK_COMMON_RX_BW_370_000_HZ},
    {384000u, LR20XX_RADIO_FSK_COMMON_RX_BW_384_000_HZ},
    {444000u, LR20XX_RADIO_FSK_COMMON_RX_BW_444_000_HZ},
    {476000u, LR20XX_RADIO_FSK_COMMON_RX_BW_476_000_HZ},
    {512000u, LR20XX_RADIO_FSK_COMMON_RX_BW_512_000_HZ},
    {533000u, LR20XX_RADIO_FSK_COMMON_RX_BW_533_000_HZ},
    {555000u, LR20XX_RADIO_FSK_COMMON_RX_BW_555_000_HZ},
    {571000u, LR20XX_RADIO_FSK_COMMON_RX_BW_571_000_HZ},
    {615000u, LR20XX_RADIO_FSK_COMMON_RX_BW_615_000_HZ},
    {666000u, LR20XX_RADIO_FSK_COMMON_RX_BW_666_000_HZ},
    {714000u, LR20XX_RADIO_FSK_COMMON_RX_BW_714_000_HZ},
    {740000u, LR20XX_RADIO_FSK_COMMON_RX_BW_740_000_HZ},
    {769000u, LR20XX_RADIO_FSK_COMMON_RX_BW_769_000_HZ},
    {888000u, LR20XX_RADIO_FSK_COMMON_RX_BW_888_000_HZ},
    {1111000u, LR20XX_RADIO_FSK_COMMON_RX_BW_1_111_000_HZ},
    {1333000u, LR20XX_RADIO_FSK_COMMON_RX_BW_1_333_000_HZ},
    {2222000u, LR20XX_RADIO_FSK_COMMON_RX_BW_2_222_000_HZ},
    {2666000u, LR20XX_RADIO_FSK_COMMON_RX_BW_2_666_000_HZ},
    {2857000u, LR20XX_RADIO_FSK_COMMON_RX_BW_2_857_000_HZ},
    {3076000u, LR20XX_RADIO_FSK_COMMON_RX_BW_3_076_000_HZ},
};

uint8_t board_radio_lr2021_bw(uint32_t hz, uint32_t *actual_hz)
{
    const size_t n = sizeof kLrBw / sizeof kLrBw[0];
    size_t i = 0;
    while (i + 1 < n && kLrBw[i].hz < hz) {
        i++;
    }
    if (actual_hz) {
        *actual_hz = kLrBw[i].hz;
    }
    return kLrBw[i].code;
}

void board_radio_lr2021_sync(const board_radio_rx_cfg_t *cfg, uint8_t out[8])
{
    const size_t n = cfg->sync_bits / 8u;
    memset(out, 0, 8);
    memcpy(out + 8 - n, cfg->sync, n);
}

/* --- CC1101 ------------------------------------------------------------------
 *
 * Datasheet SWRS061I, with fXOSC = 26 MHz: data rate (§12) is
 * (256 + M) * 2^E * f / 2^28, deviation (§16.1) f / 2^17 * (8 + M) * 2^E,
 * receive filter (§13) f / (8 * (4 + M) * 2^E). */
#define CC_XOSC 26000000ull

uint32_t board_radio_cc1101_drate_hz(uint8_t e, uint8_t m)
{
    return (uint32_t)((((256ull + m) << e) * CC_XOSC + (1ull << 27)) >> 28);
}

void board_radio_cc1101_drate(uint32_t bitrate, uint8_t *e_out, uint8_t *m_out)
{
    uint8_t best_e = 0;
    uint8_t best_m = 0;
    uint32_t best_err = UINT32_MAX;
    for (uint8_t e = 0; e < 16; e++) {
        for (uint32_t m = 0; m < 256; m++) {
            const uint32_t r = board_radio_cc1101_drate_hz(e, (uint8_t)m);
            const uint32_t err = r > bitrate ? r - bitrate : bitrate - r;
            if (err < best_err) {
                best_err = err;
                best_e = e;
                best_m = (uint8_t)m;
            }
        }
    }
    *e_out = best_e;
    *m_out = best_m;
}

uint32_t board_radio_cc1101_deviatn_hz(uint8_t deviatn)
{
    const uint8_t e = (deviatn >> 4) & 7u;
    const uint8_t m = deviatn & 7u;
    return (uint32_t)((((8ull + m) << e) * CC_XOSC + (1ull << 16)) >> 17);
}

uint8_t board_radio_cc1101_deviatn(uint32_t deviation_hz)
{
    uint8_t best = 0;
    uint32_t best_err = UINT32_MAX;
    for (uint8_t e = 0; e < 8; e++) {
        for (uint8_t m = 0; m < 8; m++) {
            const uint8_t reg = (uint8_t)((e << 4) | m);
            const uint32_t d = board_radio_cc1101_deviatn_hz(reg);
            const uint32_t err = d > deviation_hz ? d - deviation_hz : deviation_hz - d;
            if (err < best_err) {
                best_err = err;
                best = reg;
            }
        }
    }
    return best;
}

uint32_t board_radio_cc1101_chanbw_hz(uint8_t chanbw)
{
    const uint8_t e = (chanbw >> 2) & 3u;
    const uint8_t m = chanbw & 3u;
    return (uint32_t)(CC_XOSC / (8ull * (4u + m) << e));
}

uint8_t board_radio_cc1101_chanbw(uint32_t bw_hz)
{
    /* CHANBW_E:CHANBW_M as MDMCFG4's top nibble; 0x0 is the widest. */
    uint8_t best = 0;
    uint32_t best_hz = UINT32_MAX;
    for (uint8_t v = 0; v < 16; v++) {
        const uint32_t hz = board_radio_cc1101_chanbw_hz(v);
        if (hz >= bw_hz && hz < best_hz) {
            best_hz = hz;
            best = v;
        }
    }
    return best;
}

/* Register addresses, datasheet table 43. */
enum {
    CC_IOCFG2 = 0x00, CC_IOCFG0 = 0x02, CC_FIFOTHR = 0x03, CC_SYNC1 = 0x04, CC_SYNC0 = 0x05,
    CC_PKTLEN = 0x06, CC_PKTCTRL1 = 0x07, CC_PKTCTRL0 = 0x08, CC_FSCTRL1 = 0x0B, CC_MDMCFG4 = 0x10,
    CC_MDMCFG3 = 0x11, CC_MDMCFG2 = 0x12, CC_MDMCFG1 = 0x13, CC_DEVIATN = 0x15, CC_MCSM1 = 0x17,
    CC_MCSM0 = 0x18, CC_FOCCFG = 0x19, CC_BSCFG = 0x1A, CC_AGCCTRL2 = 0x1B, CC_AGCCTRL1 = 0x1C,
    CC_AGCCTRL0 = 0x1D,
};

size_t board_radio_cc1101_regs(const board_radio_rx_cfg_t *cfg, uint8_t regs[][2], size_t max)
{
    uint8_t e = 0;
    uint8_t m = 0;
    board_radio_cc1101_drate(cfg->bitrate, &e, &m);
    const uint32_t bw = cfg->bw_hz ? cfg->bw_hz : board_radio_auto_bw(cfg->bitrate, cfg->deviation_hz);
    /* Two sets of the remaining modem settings, SmartRF Studio's for 100 kbps
     * and for 4.8 kbps -- the two that were measured. BSCFG's BS_LIMIT is
     * +-6.25 % in both (its 0 failed at +1 %, docs/RADIO.md). */
    const bool fast = cfg->bitrate >= 50000u;
    const uint8_t v[][2] = {
        {CC_IOCFG2, 0x29},   /* CHIP_RDYn */
        {CC_IOCFG0, 0x06},   /* sync word seen, until the packet ends */
        {CC_FIFOTHR, 0x07},
        {CC_SYNC1, cfg->sync[0]},
        {CC_SYNC0, cfg->sync[1]},
        {CC_PKTLEN, (uint8_t)cfg->length},
        {CC_PKTCTRL1, 0x00}, /* no address, no status bytes appended */
        {CC_PKTCTRL0, 0x00}, /* fixed length, no CRC, no whitening */
        {CC_MCSM1, 0x0C},    /* stay in RX after a packet */
        {CC_MCSM0, 0x18},    /* calibrate from IDLE to RX */
        {CC_FSCTRL1, fast ? 0x08 : 0x06},
        {CC_MDMCFG4, (uint8_t)((board_radio_cc1101_chanbw(bw) << 4) | e)},
        {CC_MDMCFG3, m},
        {CC_MDMCFG2, cfg->mod == BOARD_RADIO_MOD_FSK ? 0x02 : 0x12}, /* 16/16 sync bits */
        {CC_MDMCFG1, 0x22},
        {CC_DEVIATN, board_radio_cc1101_deviatn(cfg->deviation_hz)},
        {CC_FOCCFG, fast ? 0x1D : 0x16},
        {CC_BSCFG, fast ? 0x1E : 0x6E},
        {CC_AGCCTRL2, fast ? 0xC7 : 0x43},
        {CC_AGCCTRL1, fast ? 0x00 : 0x40},
        {CC_AGCCTRL0, fast ? 0xB2 : 0x91},
    };
    const size_t n = sizeof v / sizeof v[0];
    if (n > max) {
        return 0;
    }
    memcpy(regs, v, sizeof v);
    return n;
}
