/*
 * board_radio.h on each chip: the LR2021's FSK packet engine and its wM-Bus
 * modem, V1's SX1262, and the CC1101 (board_subghz.cpp, which owns its power
 * and antenna switch). The command sequences are the ones the radio API was
 * measured with (docs/RADIO.md); change one and measure it again.
 *
 * THE BYTES ARE READ AS THEY ARRIVE. The LR2021 hands a packet's bytes to its
 * FIFO during reception (247 of 255 were read before RX_DONE), so a poll every
 * millisecond drains a 512-byte capture with the FIFO never past 19 bytes.
 * The SX1262 keeps a whole packet (255 at most) and is read at RX_DONE.
 *
 * One receiver per chip, and the LR2021 and the SX1262 never share a board,
 * so there are two: the LoRa chip's, with the state below, and the CC1101's,
 * in board_subghz.cpp. They run at once from two tasks; every SPI access
 * takes the shared bus's lock.
 *
 * LORA packets come whole at RX_DONE on both chips. The LR2021's main detector
 * takes the lowest spreading factor asked for and its side detectors the
 * others, higher ones; setting the modulation clears them, so Meshtastic's
 * own configuration leaves none behind.
 *
 * PULSES are not this file's commands: the chip's own receiver for the
 * Sub-GHz app makes the runs on its task (board_lora_subghz.h,
 * board_sx1262_ook.h, flipper_subghz's RMT worker for the CC1101), and they
 * cross to the poll through a ring (board_radio_runs.h).
 */
#include "board_radio.h"

#include <limits.h>
#include <string.h>

#include "board.h"
#include "board_lora_fsk.h"
#include "board_lora_lend.h"
#include "board_lora_subghz.h"
#include "board_radio_calc.h"
#include "board_radio_cc1101.h"
#include "board_radio_runs.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "lilygo_device_driver.h"
#include "lr20xx_radio_common.h"
#include "lr20xx_radio_fifo.h"
#include "lr20xx_radio_fsk.h"
#include "lr20xx_radio_lora.h"
#include "lr20xx_radio_wm_bus.h"
#include "lr20xx_system.h"
#include "sdkconfig.h"

/* V1 can carry an SX1262 instead of the LR2021 (the AMOLED SKU); only its
 * build has the code, as for board_sx1262_ook.cpp. */
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4) && !defined(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
#define HAS_SX1262 1
#include "board_sx1262_ook.h"
#include "sx126x.h"
#else
#define HAS_SX1262 0
#endif

static const char *TAG = "board_radio";

/* The LoRa chip's packet being put together. */
EXT_RAM_BSS_ATTR static uint8_t s_pk[512];
static board_radio_rx_kind_t s_kind;
static uint16_t s_len;
static uint16_t s_got;
static int64_t s_first_us;
static uint8_t s_sfs[8]; /* LORA: the spreading factors, the main detector's first */
static size_t s_sf_count;
static board_radio_chip_t s_lora; /* the LoRa chip receiving, or NONE */

/* The CC1101's, filled by board_subghz.cpp. */
EXT_RAM_BSS_ATTR static uint8_t s_cc_pk[256];
static bool s_cc;
static board_radio_rx_kind_t s_cc_kind;

/* PULSES: each receiver's runs on their way to the poll. 8192 runs is the
 * better part of a second of noise from the CC1101's slicer, polled every
 * millisecond or so. */
#define RUNS_CAP 8192u
#define RUNS_TAKE 1024u
EXT_RAM_BSS_ATTR static int32_t s_lora_runs_buf[RUNS_CAP];
EXT_RAM_BSS_ATTR static int32_t s_cc_runs_buf[RUNS_CAP];
EXT_RAM_BSS_ATTR static int32_t s_take[RUNS_TAKE];
static board_radio_runs_t s_lora_runs = {s_lora_runs_buf, RUNS_CAP, 0, 0, 0};
static board_radio_runs_t s_cc_runs = {s_cc_runs_buf, RUNS_CAP, 0, 0, 0};

static bool running(board_radio_chip_t chip)
{
    return chip == BOARD_RADIO_CC1101 ? s_cc : (chip != BOARD_RADIO_NONE && chip == s_lora);
}

size_t board_radio_list(board_radio_chip_t *out, size_t max)
{
    size_t n = 0;
    if (n < max && board_radio_present(BOARD_RADIO_LR2021)) {
        out[n++] = BOARD_RADIO_LR2021;
    }
    if (n < max && board_radio_present(BOARD_RADIO_SX1262)) {
        out[n++] = BOARD_RADIO_SX1262;
    }
    if (n < max && board_radio_present(BOARD_RADIO_CC1101)) {
        out[n++] = BOARD_RADIO_CC1101;
    }
    return n;
}

bool board_radio_present(board_radio_chip_t chip)
{
    switch (chip) {
    case BOARD_RADIO_LR2021:
        return board_lora_kind() == BOARD_LORA_LR2021;
    case BOARD_RADIO_SX1262:
        return HAS_SX1262 && board_lora_kind() == BOARD_LORA_SX1262;
    case BOARD_RADIO_CC1101:
        return board_radio_cc1101_present();
    default:
        return false;
    }
}

bool board_radio_caps(board_radio_chip_t chip, board_radio_caps_t *out)
{
    if (chip == BOARD_RADIO_SX1262 && !HAS_SX1262) {
        return false;
    }
    return board_radio_caps_of(chip, out);
}

/* --- LR2021 ------------------------------------------------------------------ */

#define LR_OK(x) ((x) == LR20XX_STATUS_OK)

static lr20xx_radio_fsk_pulse_shape_t lr_shape(board_radio_mod_t mod)
{
    switch (mod) {
    case BOARD_RADIO_MOD_GFSK_BT05:
        return LR20XX_RADIO_FSK_PULSE_SHAPE_GAUSSIAN_BT_0_5;
    case BOARD_RADIO_MOD_GFSK_BT10:
        return LR20XX_RADIO_FSK_PULSE_SHAPE_GAUSSIAN_BT_1_0;
    default:
        return LR20XX_RADIO_FSK_PULSE_SHAPE_DISABLED;
    }
}

static lr20xx_radio_lora_bw_t lr_lora_bw(uint32_t hz)
{
    switch (hz) {
    case 31250u:
        return LR20XX_RADIO_LORA_BW_31;
    case 41670u:
        return LR20XX_RADIO_LORA_BW_41;
    case 62500u:
        return LR20XX_RADIO_LORA_BW_62;
    case 250000u:
        return LR20XX_RADIO_LORA_BW_250;
    case 500000u:
        return LR20XX_RADIO_LORA_BW_500;
    default:
        return LR20XX_RADIO_LORA_BW_125;
    }
}

/* Lock held. The modulation first: it clears the side detectors. */
static bool lr_lora_params(usp_cpp_bus_driver::Lr20xx &r, const board_radio_rx_cfg_t *cfg)
{
    const auto ppm = [cfg](uint8_t sf) {
        return board_radio_lora_ldro(sf, cfg->bw_hz) ? LR20XX_RADIO_LORA_PPM_1_4 : LR20XX_RADIO_LORA_NO_PPM;
    };
    const auto iq = cfg->lora_invert_iq ? LR20XX_RADIO_LORA_IQ_INVERTED : LR20XX_RADIO_LORA_IQ_STANDARD;
    lr20xx_radio_lora_mod_params_t m = {};
    m.sf = (lr20xx_radio_lora_sf_t)s_sfs[0];
    m.bw = lr_lora_bw(cfg->bw_hz);
    m.cr = LR20XX_RADIO_LORA_CR_4_5; /* the header says each packet's */
    m.ppm = ppm(s_sfs[0]);
    lr20xx_radio_lora_pkt_params_t p = {};
    p.preamble_len_in_symb = cfg->lora_preamble;
    p.pkt_mode = LR20XX_RADIO_LORA_PKT_EXPLICIT;
    p.pld_len_in_bytes = 255;
    p.crc = LR20XX_RADIO_LORA_CRC_ENABLED;
    p.iq = iq;
    lr20xx_radio_lora_side_detector_cfg_t side[3] = {};
    uint8_t sync[3] = {};
    const uint8_t sides = (uint8_t)(s_sf_count - 1u);
    for (uint8_t i = 0; i < sides; i++) {
        side[i].sf = (lr20xx_radio_lora_sf_t)s_sfs[i + 1];
        side[i].ppm = ppm(s_sfs[i + 1]);
        side[i].iq = iq;
        sync[i] = cfg->sync[0];
    }
    return LR_OK(r.Invoke(lr20xx_radio_lora_set_modulation_params, &m)) &&
           LR_OK(r.Invoke(lr20xx_radio_lora_set_packet_params, &p)) &&
           LR_OK(r.Invoke(lr20xx_radio_lora_set_syncword, cfg->sync[0])) &&
           (sides == 0 || (LR_OK(r.Invoke(lr20xx_radio_lora_configure_side_detectors, side, sides)) &&
                              LR_OK(r.Invoke(lr20xx_radio_lora_set_side_detector_syncwords, sync, sides))));
}

static lr20xx_radio_common_pkt_type_t lr_pkt_type(board_radio_rx_kind_t kind)
{
    switch (kind) {
    case BOARD_RADIO_RX_WMBUS:
        return LR20XX_RADIO_COMMON_PKT_TYPE_WM_BUS;
    case BOARD_RADIO_RX_LORA:
        return LR20XX_RADIO_COMMON_PKT_TYPE_LORA;
    default:
        return LR20XX_RADIO_COMMON_PKT_TYPE_FSK;
    }
}

/* Lock held. The common part, then the packet type's own parameters. */
static bool lr_setup(usp_cpp_bus_driver::Lr20xx &r, const board_radio_rx_cfg_t *cfg)
{
    const lr20xx_radio_common_front_end_calibration_value_t cal = {LR20XX_RADIO_COMMON_RX_PATH_LF, cfg->freq_hz};
    const bool wmbus = cfg->kind == BOARD_RADIO_RX_WMBUS;
    r.Invoke(lr20xx_system_clear_errors);
    bool ok = LR_OK(r.Invoke(lr20xx_system_set_standby_mode, LR20XX_SYSTEM_STANDBY_MODE_XOSC)) &&
              LR_OK(r.Invoke(lr20xx_system_set_dio_irq_cfg, LR20XX_SYSTEM_DIO_11, LR20XX_SYSTEM_IRQ_NONE)) &&
              LR_OK(r.Invoke(lr20xx_radio_common_set_pkt_type, lr_pkt_type(cfg->kind))) &&
              LR_OK(r.Invoke(lr20xx_radio_common_set_rx_path, LR20XX_RADIO_COMMON_RX_PATH_LF,
                  LR20XX_RADIO_COMMON_RX_PATH_BOOST_MODE_7)) &&
              LR_OK(r.Invoke(lr20xx_radio_common_calibrate_front_end_helper, &cal, (uint8_t)1)) &&
              LR_OK(r.Invoke(lr20xx_radio_common_set_rf_freq, cfg->freq_hz));
    if (ok && wmbus) {
        /* The modem picks its own filter and preamble detector; format A is
         * what the meters around were heard in. */
        lr20xx_radio_wm_bus_params_t p = {};
        p.mode = (lr20xx_radio_wm_bus_mode_t)cfg->wmbus_mode;
        p.rx_bw = LR20XX_RADIO_FSK_COMMON_RX_BW_AUTO;
        p.pkt_format = LR20XX_RADIO_WM_BUS_PKT_FORMAT_A;
        p.addr_filtering = LR20XX_RADIO_WM_BUS_ADDR_FILTERING_DISABLED;
        p.payload_length = 255;
        p.preamble_len = 48;
        p.preamble_len_detect = 0xFF;
        ok = LR_OK(r.Invoke(lr20xx_radio_wm_bus_set_params, &p));
    } else if (ok && cfg->kind == BOARD_RADIO_RX_LORA) {
        ok = lr_lora_params(r, cfg);
    } else if (ok) {
        lr20xx_radio_fsk_mod_params_t m = {};
        m.bitrate_unit = LR20XX_RADIO_FSK_MOD_PARAMS_BR_IN_BPS;
        m.bitrate = cfg->bitrate;
        m.pulse_shape = lr_shape(cfg->mod);
        m.bw = (lr20xx_radio_fsk_common_bw_t)board_radio_lr2021_bw(
            cfg->bw_hz ? cfg->bw_hz : board_radio_auto_bw(cfg->bitrate, cfg->deviation_hz), nullptr);
        m.fdev_in_hz = cfg->deviation_hz;
        /* No preamble detector: the sync word alone starts a packet. Raw
         * bytes, a fixed count, nothing checked or undone by the chip. */
        lr20xx_radio_fsk_pkt_params_t p = {};
        p.pbl_length_in_bit = 8;
        p.preamble_detector = LR20XX_RADIO_FSK_PREAMBLE_DETECTOR_DISABLED;
        p.long_preamble_enabled = false;
        p.address_filtering = LR20XX_RADIO_FSK_ADDRESS_FILTERING_DISABLED;
        p.header_mode = LR20XX_RADIO_FSK_HEADER_IMPLICIT;
        p.payload_length_unit = LR20XX_RADIO_FSK_PAYLOAD_LENGTH_IN_BYTE;
        p.payload_length = cfg->length;
        p.crc = LR20XX_RADIO_FSK_CRC_OFF;
        p.whitening = LR20XX_RADIO_FSK_WHITENING_OFF;
        uint8_t sync[8];
        board_radio_lr2021_sync(cfg, sync);
        ok = LR_OK(r.Invoke(lr20xx_radio_fsk_set_modulation_params, &m)) &&
             LR_OK(r.Invoke(lr20xx_radio_fsk_set_packet_params, &p)) &&
             LR_OK(r.Invoke(lr20xx_radio_fsk_set_syncword, sync, cfg->sync_bits, LR20XX_RADIO_FSK_SYNCWORD_MSBF));
    }
    ok = ok && LR_OK(r.Invoke(lr20xx_radio_fifo_clear_rx)) &&
         LR_OK(r.Invoke(lr20xx_system_clear_irq_status, LR20XX_SYSTEM_IRQ_ALL_MASK)) &&
         LR_OK(r.Invoke(lr20xx_radio_common_set_rx_with_timeout_in_rtc_step, (uint32_t)0xFFFFFF));
    lr20xx_radio_fifo_flag_t rf = 0;
    lr20xx_radio_fifo_flag_t tf = 0;
    r.Invoke(lr20xx_radio_fifo_get_and_clear_irq_flags, &rf, &tf);
    if (!ok) {
        lr20xx_system_errors_t err = 0;
        r.Invoke(lr20xx_system_get_errors, &err);
        ESP_LOGE(TAG, "LR2021 refused the receiver: errors 0x%04X", err);
    }
    return ok;
}

static board_radio_err_t lr_start(const board_radio_rx_cfg_t *cfg, volatile bool *cancel)
{
    if (!board_lora_lend_take(cancel)) {
        return BOARD_RADIO_E_BUSY;
    }
    board_lora_lend_lock();
    const bool ok = lr_setup(*board_lora_lend_chip(), cfg);
    board_lora_lend_unlock();
    if (!ok) {
        board_lora_lend_give();
        return BOARD_RADIO_E_FAILED;
    }
    return BOARD_RADIO_OK;
}

static bool lr_irq(usp_cpp_bus_driver::Lr20xx &r, uint32_t *irq)
{
    lr20xx_system_stat1_t s1 = {};
    lr20xx_system_stat2_t s2 = {};
    lr20xx_system_irq_mask_t m = LR20XX_SYSTEM_IRQ_NONE;
    if (!LR_OK(r.Invoke(lr20xx_system_get_status, &s1, &s2, &m))) {
        return false;
    }
    *irq = (uint32_t)m;
    if (m) {
        r.Invoke(lr20xx_system_clear_irq_status, m);
    }
    return true;
}

/* Lock held. A packet is done when all its bytes are in; its RSSI comes with
 * RX_DONE, which arrives in the same poll or the next. */
static bool lr_poll_packet(usp_cpp_bus_driver::Lr20xx &r, board_radio_packet_t *out)
{
    uint32_t irq = 0;
    if (!lr_irq(r, &irq)) {
        return false;
    }
    uint16_t lvl = 0;
    r.Invoke(lr20xx_radio_fifo_get_rx_level, &lvl);
    while (lvl && s_got < s_len) {
        const uint16_t take = lvl < s_len - s_got ? lvl : (uint16_t)(s_len - s_got);
        if (s_got == 0) {
            s_first_us = esp_timer_get_time();
        }
        r.Invoke(lr20xx_radio_fifo_read_rx, s_pk + s_got, take);
        s_got = (uint16_t)(s_got + take);
        lvl = (uint16_t)(lvl - take);
    }
    lr20xx_radio_fifo_flag_t rf = 0;
    lr20xx_radio_fifo_flag_t tf = 0;
    r.Invoke(lr20xx_radio_fifo_get_and_clear_irq_flags, &rf, &tf);
    if (s_got < s_len || !(irq & LR20XX_SYSTEM_IRQ_RX_DONE)) {
        return true;
    }
    lr20xx_radio_fsk_packet_status_t ps = {};
    const bool st = LR_OK(r.Invoke(lr20xx_radio_fsk_get_packet_status, &ps));
    out->data = s_pk;
    out->len = s_len;
    out->t_us = s_first_us;
    out->rssi_x2 = st ? (int16_t)(ps.rssi_sync_in_dbm * 2 - ps.rssi_sync_half_dbm_count) : INT16_MIN;
    out->lqi = st ? ps.link_quality_indicator : 0;
    out->crc_bad = 0;
    s_got = 0;
    return true;
}

/* Lock held. The modem hands over a whole frame at RX_DONE (or at a CRC or
 * length error), from its C field, without L and the CRCs. */
static bool lr_poll_wmbus(usp_cpp_bus_driver::Lr20xx &r, board_radio_packet_t *out)
{
    uint32_t irq = 0;
    if (!lr_irq(r, &irq)) {
        return false;
    }
    if (!(irq & (LR20XX_SYSTEM_IRQ_RX_DONE | LR20XX_SYSTEM_IRQ_CRC_ERROR | LR20XX_SYSTEM_IRQ_LEN_ERROR))) {
        return true;
    }
    const int64_t now = esp_timer_get_time();
    lr20xx_radio_wm_bus_pkt_status_t ps = {};
    const bool st = LR_OK(r.Invoke(lr20xx_radio_wm_bus_get_pkt_status, &ps));
    uint16_t lvl = 0;
    r.Invoke(lr20xx_radio_fifo_get_rx_level, &lvl);
    const uint16_t take = lvl < sizeof s_pk ? lvl : (uint16_t)sizeof s_pk;
    if (take) {
        r.Invoke(lr20xx_radio_fifo_read_rx, s_pk, take);
    }
    r.Invoke(lr20xx_radio_fifo_clear_rx);
    if (!take) {
        return true;
    }
    out->data = s_pk;
    out->len = take;
    out->t_us = now;
    out->rssi_x2 = st ? (int16_t)(ps.rssi_avg_in_dbm * 2 - ps.rssi_avg_half_dbm_count) : INT16_MIN;
    out->lqi = st ? ps.link_quality_indicator : 0;
    /* A length error leaves no per-block answer: every block is suspect. */
    /* A length error leaves no block checked: every bit says bad. */
    const bool checked = st && !(irq & LR20XX_SYSTEM_IRQ_LEN_ERROR);
    out->crc_bad = checked ? ps.crc_errors : UINT32_MAX;
    return true;
}

/* Lock held. A packet, or its failed header or CRC, at the chip's flags. */
static bool lr_poll_lora(usp_cpp_bus_driver::Lr20xx &r, board_radio_packet_t *out)
{
    constexpr uint32_t kBad =
        LR20XX_SYSTEM_IRQ_CRC_ERROR | LR20XX_SYSTEM_IRQ_LEN_ERROR | LR20XX_SYSTEM_IRQ_LORA_HEADER_ERROR;
    uint32_t irq = 0;
    if (!lr_irq(r, &irq)) {
        return false;
    }
    if (!(irq & (LR20XX_SYSTEM_IRQ_RX_DONE | kBad))) {
        return true;
    }
    out->t_us = esp_timer_get_time();
    lr20xx_radio_lora_packet_status_t ps = {};
    const bool got = !(irq & kBad) && LR_OK(r.Invoke(lr20xx_radio_lora_get_packet_status, &ps)) &&
                     ps.packet_length_bytes &&
                     LR_OK(r.Invoke(lr20xx_radio_fifo_read_rx, s_pk, (uint16_t)ps.packet_length_bytes));
    r.Invoke(lr20xx_radio_fifo_clear_rx);
    if (!got) {
        out->lora_bad = true;
        return true;
    }
    out->data = s_pk;
    out->len = ps.packet_length_bytes;
    out->rssi_x2 = (int16_t)(ps.rssi_signal_pkt_in_dbm * 2 - ps.rssi_signal_pkt_half_dbm_count);
    out->snr_x4 = ps.snr_pkt_raw;
    out->lora_sf = board_radio_lora_detector_sf(s_sfs, s_sf_count, ps.detector);
    out->lora_cr = board_radio_lora_lr_cr((uint8_t)ps.cr);
    out->lora_crc = ps.crc == LR20XX_RADIO_LORA_CRC_ENABLED ? 2u : 0u;
    return true;
}

static board_radio_err_t lr_poll(board_radio_sink sink, void *ctx)
{
    board_radio_packet_t p = {};
    board_lora_lend_lock();
    auto &r = *board_lora_lend_chip();
    bool ok;
    switch (s_kind) {
    case BOARD_RADIO_RX_WMBUS:
        ok = lr_poll_wmbus(r, &p);
        break;
    case BOARD_RADIO_RX_LORA:
        ok = lr_poll_lora(r, &p);
        break;
    default:
        ok = lr_poll_packet(r, &p);
        break;
    }
    board_lora_lend_unlock();
    if (!ok) {
        return BOARD_RADIO_E_FAILED;
    }
    if (p.data || p.lora_bad) {
        sink(&p, ctx);
    }
    return BOARD_RADIO_OK;
}

static void lr_stop(void)
{
    board_lora_lend_lock();
    board_lora_lend_chip()->Invoke(lr20xx_system_set_standby_mode, LR20XX_SYSTEM_STANDBY_MODE_XOSC);
    board_lora_lend_unlock();
    board_lora_lend_give();
}

/* --- SX1262 (V1's AMOLED SKU) ------------------------------------------------- */

#if HAS_SX1262
#define SX_OK(x) ((x) == SX126X_STATUS_OK)

static const void *sx_context(void)
{
    auto *chip = board_lora_lend_sx1262();
    return chip ? chip->context() : nullptr;
}

/* Image calibration over 10 MHz around the carrier (datasheet §9.2.1). */
static bool sx_cal_img(const void *c, uint32_t freq_hz)
{
    const uint16_t mhz = (uint16_t)(freq_hz / 1000000u);
    return SX_OK(sx126x_cal_img_in_mhz(c, (uint16_t)(mhz - 5u), (uint16_t)(mhz + 5u)));
}

/* Into receive until told otherwise, the flags readable and on no pin. */
static bool sx_listen(const void *c)
{
    return SX_OK(sx126x_set_buffer_base_address(c, 0, 0)) &&
           SX_OK(sx126x_set_dio_irq_params(c, SX126X_IRQ_ALL, SX126X_IRQ_NONE, SX126X_IRQ_NONE, SX126X_IRQ_NONE)) &&
           SX_OK(sx126x_cfg_rx_boosted(c, true)) && SX_OK(sx126x_clear_irq_status(c, SX126X_IRQ_ALL)) &&
           SX_OK(sx126x_set_rx_with_timeout_in_rtc_step(c, SX126X_RX_CONTINUOUS));
}

static sx126x_lora_bw_t sx_lora_bw(uint32_t hz)
{
    static const struct {
        uint32_t hz;
        sx126x_lora_bw_t bw;
    } kBw[] = {
        {7810u, SX126X_LORA_BW_007},
        {10420u, SX126X_LORA_BW_010},
        {15630u, SX126X_LORA_BW_015},
        {20830u, SX126X_LORA_BW_020},
        {31250u, SX126X_LORA_BW_031},
        {41670u, SX126X_LORA_BW_041},
        {62500u, SX126X_LORA_BW_062},
        {250000u, SX126X_LORA_BW_250},
        {500000u, SX126X_LORA_BW_500},
    };
    for (const auto &b : kBw) {
        if (b.hz == hz) {
            return b.bw;
        }
    }
    return SX126X_LORA_BW_125;
}

static bool sx_setup_lora(const void *c, const board_radio_rx_cfg_t *cfg)
{
    sx126x_mod_params_lora_t m = {};
    m.sf = (sx126x_lora_sf_t)s_sfs[0];
    m.bw = sx_lora_bw(cfg->bw_hz);
    m.cr = SX126X_LORA_CR_4_5; /* the header says each packet's */
    m.ldro = board_radio_lora_ldro(s_sfs[0], cfg->bw_hz) ? 1u : 0u;
    sx126x_pkt_params_lora_t p = {};
    p.preamble_len_in_symb = cfg->lora_preamble;
    p.header_type = SX126X_LORA_PKT_EXPLICIT;
    p.pld_len_in_bytes = 255;
    p.crc_is_on = true;
    p.invert_iq_is_on = cfg->lora_invert_iq;
    return SX_OK(sx126x_set_standby(c, SX126X_STANDBY_CFG_XOSC)) &&
           SX_OK(sx126x_set_dio_irq_params(c, SX126X_IRQ_NONE, SX126X_IRQ_NONE, SX126X_IRQ_NONE, SX126X_IRQ_NONE)) &&
           SX_OK(sx126x_set_pkt_type(c, SX126X_PKT_TYPE_LORA)) && sx_cal_img(c, cfg->freq_hz) &&
           SX_OK(sx126x_set_standby(c, SX126X_STANDBY_CFG_XOSC)) && SX_OK(sx126x_set_rf_freq(c, cfg->freq_hz)) &&
           SX_OK(sx126x_set_lora_mod_params(c, &m)) && SX_OK(sx126x_set_lora_pkt_params(c, &p)) &&
           SX_OK(sx126x_set_lora_sync_word(c, cfg->sync[0])) && sx_listen(c);
}

static bool sx_setup(const void *c, const board_radio_rx_cfg_t *cfg)
{
    if (cfg->kind == BOARD_RADIO_RX_LORA) {
        return sx_setup_lora(c, cfg);
    }
    uint8_t bw = SX126X_GFSK_BW_234300;
    sx126x_get_gfsk_bw_param(cfg->bw_hz ? cfg->bw_hz : board_radio_auto_bw(cfg->bitrate, cfg->deviation_hz), &bw);
    sx126x_mod_params_gfsk_t m = {};
    m.br_in_bps = cfg->bitrate;
    m.fdev_in_hz = cfg->deviation_hz;
    switch (cfg->mod) {
    case BOARD_RADIO_MOD_GFSK_BT05:
        m.pulse_shape = SX126X_GFSK_PULSE_SHAPE_BT_05;
        break;
    case BOARD_RADIO_MOD_GFSK_BT10:
        m.pulse_shape = SX126X_GFSK_PULSE_SHAPE_BT_1;
        break;
    default:
        m.pulse_shape = SX126X_GFSK_PULSE_SHAPE_OFF;
        break;
    }
    m.bw_dsb_param = (sx126x_gfsk_bw_t)bw;
    sx126x_pkt_params_gfsk_t p = {};
    p.preamble_len_in_bits = 16;
    p.preamble_detector = SX126X_GFSK_PREAMBLE_DETECTOR_MIN_8BITS;
    p.sync_word_len_in_bits = cfg->sync_bits;
    p.address_filtering = SX126X_GFSK_ADDRESS_FILTERING_DISABLE;
    p.header_type = SX126X_GFSK_PKT_FIX_LEN;
    p.pld_len_in_bytes = (uint8_t)cfg->length;
    p.crc_type = SX126X_GFSK_CRC_OFF;
    p.dc_free = SX126X_GFSK_DC_FREE_OFF;
    return SX_OK(sx126x_set_standby(c, SX126X_STANDBY_CFG_XOSC)) &&
           SX_OK(sx126x_set_dio_irq_params(c, SX126X_IRQ_NONE, SX126X_IRQ_NONE, SX126X_IRQ_NONE, SX126X_IRQ_NONE)) &&
           SX_OK(sx126x_set_pkt_type(c, SX126X_PKT_TYPE_GFSK)) && sx_cal_img(c, cfg->freq_hz) &&
           SX_OK(sx126x_set_standby(c, SX126X_STANDBY_CFG_XOSC)) && SX_OK(sx126x_set_rf_freq(c, cfg->freq_hz)) &&
           SX_OK(sx126x_set_gfsk_mod_params(c, &m)) && SX_OK(sx126x_set_gfsk_pkt_params(c, &p)) &&
           SX_OK(sx126x_set_gfsk_sync_word(c, cfg->sync, (uint8_t)(cfg->sync_bits / 8u))) && sx_listen(c);
}

static board_radio_err_t sx_start(const board_radio_rx_cfg_t *cfg, volatile bool *cancel)
{
    if (!board_lora_lend_take(cancel)) {
        return BOARD_RADIO_E_BUSY;
    }
    const void *c = sx_context();
    board_lora_lend_lock();
    const bool ok = c && sx_setup(c, cfg);
    board_lora_lend_unlock();
    if (!ok) {
        ESP_LOGE(TAG, "SX1262 refused the receiver");
        board_lora_lend_give();
        return BOARD_RADIO_E_FAILED;
    }
    return BOARD_RADIO_OK;
}

/* Lock held. RX_DONE comes with CRC_ERROR when the CRC failed; a failed
 * header comes alone. */
static void sx_take_lora(const void *c, sx126x_irq_mask_t f, board_radio_packet_t *p)
{
    constexpr sx126x_irq_mask_t kBad = SX126X_IRQ_CRC_ERROR | SX126X_IRQ_HEADER_ERROR;
    if (!(f & (SX126X_IRQ_RX_DONE | kBad))) {
        return;
    }
    p->t_us = esp_timer_get_time();
    sx126x_rx_buffer_status_t st = {};
    sx126x_pkt_status_lora_t ps = {};
    sx126x_lora_cr_t cr = SX126X_LORA_CR_4_5;
    bool crc = false;
    const bool got = !(f & kBad) && SX_OK(sx126x_get_rx_buffer_status(c, &st)) && st.pld_len_in_bytes &&
                     SX_OK(sx126x_get_lora_pkt_status(c, &ps)) &&
                     SX_OK(sx126x_get_lora_params_from_header(c, &cr, &crc)) &&
                     SX_OK(sx126x_read_buffer(c, st.buffer_start_pointer, s_pk, st.pld_len_in_bytes));
    if (!got) {
        p->lora_bad = true;
        return;
    }
    p->data = s_pk;
    p->len = st.pld_len_in_bytes;
    p->rssi_x2 = (int16_t)(ps.signal_rssi_pkt_in_dbm * 2);
    p->snr_x4 = (int8_t)(ps.snr_pkt_in_db * 4);
    p->lora_sf = s_sfs[0];
    p->lora_cr = (uint8_t)(4u + cr);
    p->lora_crc = crc ? 1u : 0u;
}

static board_radio_err_t sx_poll(board_radio_sink sink, void *ctx)
{
    const void *c = sx_context();
    if (!c) {
        return BOARD_RADIO_E_FAILED;
    }
    sx126x_irq_mask_t f = 0;
    board_radio_packet_t p = {};
    board_lora_lend_lock();
    if (!SX_OK(sx126x_get_irq_status(c, &f))) {
        board_lora_lend_unlock();
        return BOARD_RADIO_E_FAILED;
    }
    if (s_kind == BOARD_RADIO_RX_LORA) {
        sx_take_lora(c, f, &p);
    } else if (f & SX126X_IRQ_RX_DONE) {
        sx126x_rx_buffer_status_t st = {};
        sx126x_pkt_status_gfsk_t ps = {};
        const bool got = SX_OK(sx126x_get_rx_buffer_status(c, &st)) && SX_OK(sx126x_get_gfsk_pkt_status(c, &ps)) &&
                         SX_OK(sx126x_read_buffer(c, st.buffer_start_pointer, s_pk, st.pld_len_in_bytes));
        if (got && st.pld_len_in_bytes == s_len) {
            p.data = s_pk;
            p.len = s_len;
            p.t_us = esp_timer_get_time();
            p.rssi_x2 = (int16_t)(ps.rssi_sync * 2);
        }
    }
    if (f) {
        sx126x_clear_irq_status(c, f);
    }
    board_lora_lend_unlock();
    if (p.data || p.lora_bad) {
        sink(&p, ctx);
    }
    return BOARD_RADIO_OK;
}

static void sx_stop(void)
{
    const void *c = sx_context();
    if (c) {
        board_lora_lend_lock();
        sx126x_set_standby(c, SX126X_STANDBY_CFG_XOSC);
        board_lora_lend_unlock();
    }
    board_lora_lend_give();
}
#endif

/* --- PULSES ------------------------------------------------------------------- */

static void runs_sink(int32_t run_us, void *ctx)
{
    board_radio_runs_push((board_radio_runs_t *)ctx, run_us);
}

static board_radio_err_t lp_start(board_radio_chip_t chip, const board_radio_rx_cfg_t *cfg)
{
    board_radio_runs_reset(&s_lora_runs);
    /* No fallback: board_subghz.cpp slices the I/Q stream on the P4 when the
     * chip's program does not start, for the Sub-GHz app. Here the session
     * reports the failure instead. */
    bool ok = false;
    if (chip == BOARD_RADIO_LR2021) {
        if (board_lora_ook_rx_running() || board_lora_fsk_rx_running()) {
            return BOARD_RADIO_E_BUSY;
        }
        if (cfg->pulse_mod == BOARD_RADIO_PULSE_FSK) {
            /* 0, as on the CC1101: its FM476 preset. */
            const uint32_t dev = cfg->deviation_hz ? cfg->deviation_hz : 47607u;
            return board_lora_fsk_rx_start(cfg->freq_hz, dev, runs_sink, &s_lora_runs) ? BOARD_RADIO_OK
                                                                                      : BOARD_RADIO_E_BUSY;
        }
        ok = board_lora_ook_rx_start(cfg->freq_hz, runs_sink, &s_lora_runs, nullptr);
    }
#if HAS_SX1262
    if (chip == BOARD_RADIO_SX1262) {
        if (board_sx1262_ook_rx_running()) {
            return BOARD_RADIO_E_BUSY;
        }
        ok = board_sx1262_ook_rx_start(cfg->freq_hz, runs_sink, &s_lora_runs);
    }
#endif
    return ok ? BOARD_RADIO_OK : BOARD_RADIO_E_BUSY;
}

static bool lp_running(board_radio_chip_t chip, float *rssi)
{
    if (chip == BOARD_RADIO_LR2021 && board_lora_fsk_rx_running()) {
        *rssi = board_lora_fsk_rx_rssi();
        return true;
    }
    if (chip == BOARD_RADIO_LR2021) {
        *rssi = board_lora_ook_rx_rssi();
        return board_lora_ook_rx_running();
    }
#if HAS_SX1262
    if (chip == BOARD_RADIO_SX1262) {
        *rssi = board_sx1262_ook_rx_rssi();
        return board_sx1262_ook_rx_running();
    }
#endif
    return false;
}

static void lp_stop(board_radio_chip_t chip)
{
    if (chip == BOARD_RADIO_LR2021) {
        board_lora_ook_rx_stop();
        board_lora_fsk_rx_stop();
    }
#if HAS_SX1262
    if (chip == BOARD_RADIO_SX1262) {
        board_sx1262_ook_rx_stop();
    }
#endif
}

/* The runs since the last poll, a chunk to a call, with the RSSI now. */
static void runs_deliver(board_radio_runs_t *r, float rssi, board_radio_sink sink, void *ctx)
{
    for (;;) {
        const uint32_t n = board_radio_runs_take(r, s_take, RUNS_TAKE);
        if (n == 0) {
            return;
        }
        board_radio_packet_t p = {};
        p.data = (const uint8_t *)s_take;
        p.len = (uint16_t)(n * sizeof(int32_t));
        p.t_us = esp_timer_get_time();
        p.rssi_x2 = rssi > -127.0f ? (int16_t)(rssi * 2.0f) : INT16_MIN;
        p.dropped = __atomic_load_n(&r->dropped, __ATOMIC_RELAXED);
        sink(&p, ctx);
        if (n < RUNS_TAKE) {
            return;
        }
    }
}

bool board_radio_receiving(board_radio_chip_t chip)
{
    return running(chip);
}

/* --- dispatch ------------------------------------------------------------------ */

board_radio_err_t board_radio_rx_start(board_radio_chip_t chip, const board_radio_rx_cfg_t *cfg,
    volatile bool *cancel)
{
    if (chip == BOARD_RADIO_CC1101 ? s_cc : s_lora != BOARD_RADIO_NONE) {
        return BOARD_RADIO_E_BUSY;
    }
    if (!board_radio_present(chip)) {
        return BOARD_RADIO_E_GONE;
    }
    if (chip != BOARD_RADIO_CC1101) {
        s_kind = cfg->kind;
        s_len = cfg->length;
        s_got = 0;
        s_sf_count = board_radio_lora_sf_list(cfg->lora_sfs, s_sfs);
    } else {
        s_cc_kind = cfg->kind;
    }
    board_radio_err_t e = BOARD_RADIO_E_GONE;
    if (cfg->kind == BOARD_RADIO_RX_PULSES) {
        if (chip == BOARD_RADIO_CC1101) {
            board_radio_runs_reset(&s_cc_runs);
            e = board_radio_cc1101_pulses_start(cfg, runs_sink, &s_cc_runs);
        } else {
            e = lp_start(chip, cfg);
        }
    } else {
        switch (chip) {
        case BOARD_RADIO_LR2021:
            e = lr_start(cfg, cancel);
            break;
#if HAS_SX1262
        case BOARD_RADIO_SX1262:
            e = sx_start(cfg, cancel);
            break;
#endif
        case BOARD_RADIO_CC1101:
            e = board_radio_cc1101_start(cfg, s_cc_pk);
            break;
        default:
            break;
        }
    }
    if (e == BOARD_RADIO_OK) {
        if (chip == BOARD_RADIO_CC1101) {
            s_cc = true;
        } else {
            s_lora = chip;
        }
        ESP_LOGI(TAG, "%s receiving at %lu Hz", chip == BOARD_RADIO_LR2021 ? "LR2021"
                                               : chip == BOARD_RADIO_SX1262 ? "SX1262" : "CC1101",
            (unsigned long)cfg->freq_hz);
    }
    return e;
}

board_radio_err_t board_radio_rx_poll(board_radio_chip_t chip, board_radio_sink sink, void *ctx)
{
    if (!running(chip)) {
        return BOARD_RADIO_E_GONE;
    }
    if (chip == BOARD_RADIO_CC1101 && s_cc_kind == BOARD_RADIO_RX_PULSES) {
        if (!board_radio_cc1101_present()) {
            return BOARD_RADIO_E_GONE;
        }
        runs_deliver(&s_cc_runs, board_radio_cc1101_pulses_rssi(), sink, ctx);
        return BOARD_RADIO_OK;
    }
    if (chip != BOARD_RADIO_CC1101 && s_kind == BOARD_RADIO_RX_PULSES) {
        float rssi = -127.0f;
        const bool on = lp_running(chip, &rssi);
        runs_deliver(&s_lora_runs, rssi, sink, ctx);
        return on ? BOARD_RADIO_OK : BOARD_RADIO_E_FAILED;
    }
    switch (chip) {
    case BOARD_RADIO_LR2021:
        return lr_poll(sink, ctx);
#if HAS_SX1262
    case BOARD_RADIO_SX1262:
        return sx_poll(sink, ctx);
#endif
    case BOARD_RADIO_CC1101:
        return board_radio_cc1101_poll(sink, ctx);
    default:
        return BOARD_RADIO_E_GONE;
    }
}

void board_radio_rx_stop(board_radio_chip_t chip)
{
    if (!running(chip)) {
        return;
    }
    if (chip != BOARD_RADIO_CC1101 && s_kind == BOARD_RADIO_RX_PULSES) {
        lp_stop(chip);
        s_lora = BOARD_RADIO_NONE;
        return;
    }
    switch (chip) {
    case BOARD_RADIO_LR2021:
        lr_stop();
        break;
#if HAS_SX1262
    case BOARD_RADIO_SX1262:
        sx_stop();
        break;
#endif
    case BOARD_RADIO_CC1101:
        board_radio_cc1101_stop();
        break;
    default:
        break;
    }
    if (chip == BOARD_RADIO_CC1101) {
        s_cc = false;
    } else {
        s_lora = BOARD_RADIO_NONE;
    }
}
