/* os_rf_check.h: see there. */
#include "os_rf_check.h"

#include <string.h>

#include "board_iq.h"
#include "os_rf_iq.h"
#include "os_svc.h"

_Static_assert(OS_RF_CUT_RATE_HZ == BOARD_IQ_RATE_HZ, "the board's own rate");

void os_rf_info_from_caps(board_radio_chip_t chip, const board_radio_caps_t *caps, os_rf_info_t *out)
{
    memset(out, 0, sizeof *out);
    out->size = sizeof *out;
    out->chip = (os_rf_chip_t)chip;
    out->name = caps->name;
    /* Every radio here takes wM-Bus: the LR2021 one mode at a time on its
     * modem, the others both at once through the firmware's decoder. */
    out->modes = OS_RF_PACKET | OS_RF_FRAME | (caps->pulse_mods ? (uint32_t)OS_RF_PULSES : 0u) |
                 (caps->lora_sfs ? (uint32_t)OS_RF_LORA : 0u) | (caps->iq ? (uint32_t)OS_RF_IQ : 0u);
    out->mods = caps->mods;
    out->protocols = 1u << OS_RF_PROTO_WMBUS;
    out->wmbus_modes = (1u << OS_RF_WMBUS_T1) | (1u << OS_RF_WMBUS_C1) |
                       (caps->wmbus ? 0u : 1u << OS_RF_WMBUS_T1C1);
    out->band_count = caps->band_count;
    for (uint8_t i = 0; i < caps->band_count && i < OS_RF_BANDS_MAX; i++) {
        out->bands[i].lo_hz = caps->band_lo[i];
        out->bands[i].hi_hz = caps->band_hi[i];
    }
    out->bitrate_min = caps->bitrate_min;
    out->bitrate_max = caps->bitrate_max;
    out->deviation_max = caps->deviation_max;
    out->bw_max = caps->bw_max;
    out->packet_max = caps->packet_max;
    out->sync_bits_min = caps->sync_bits_min;
    out->sync_bits_max = caps->sync_bits_max;
    out->bitrate_tol_ppm = caps->bitrate_tol_ppm;
    out->pauses_mesh = caps->pauses_mesh;
    out->on_accessory = caps->on_accessory;
    out->os_chip = chip == BOARD_RADIO_CC1101 ? OS_CHIP_CC1101 : OS_CHIP_LORA;
    out->pulse_mods = caps->pulse_mods;
    out->pulse_res_us = caps->pulse_res_us;
    out->lora_sfs = caps->lora_sfs;
    out->lora_sf_count = caps->lora_sf_count;
    out->lora_bw_count = caps->lora_bw_count;
    for (uint8_t i = 0; i < caps->lora_bw_count && i < OS_RF_LORA_BWS_MAX; i++) {
        out->lora_bw_hz[i] = caps->lora_bw_hz[i];
    }
    if (caps->iq) {
        out->iq_rate_count = 1;
        out->iq_rate_hz[0] = OS_RF_CUT_RATE_HZ;
        out->iq_flat_hz[0] = OS_RF_CUT_FLAT_HZ;
        out->iq_samples_max = out->iq_samples_quick = OS_RF_CUT_SAMPLES_MAX;
        out->iq_gain_max = BOARD_IQ_GAIN_MAX;
        out->iq_clock_hz = OS_RF_CUT_CLOCK_HZ;
    }
}

static bool in_band(const board_radio_caps_t *caps, uint32_t hz)
{
    for (uint8_t i = 0; i < caps->band_count; i++) {
        if (hz >= caps->band_lo[i] && hz <= caps->band_hi[i]) {
            return true;
        }
    }
    return false;
}

/* A decoded protocol's frames: wM-Bus's. */
static os_rf_err_t check_frame(
    const board_radio_caps_t *caps, const os_rf_cfg_t *cfg, board_radio_rx_cfg_t *out, uint32_t *decode)
{
    const bool one = cfg->proto_mode == OS_RF_WMBUS_T1 || cfg->proto_mode == OS_RF_WMBUS_C1;
    const bool both = cfg->proto_mode == OS_RF_WMBUS_T1C1 && !caps->wmbus;
    if (cfg->proto != OS_RF_PROTO_WMBUS || !(one || both)) {
        return OS_RF_E_PROTO;
    }
    out->freq_hz = cfg->freq_hz ? cfg->freq_hz : OS_RF_WMBUS_HZ;
    if (!in_band(caps, out->freq_hz)) {
        return OS_RF_E_FREQ;
    }
    if (caps->wmbus) {
        out->kind = BOARD_RADIO_RX_WMBUS;
        out->wmbus_mode = (board_radio_wmbus_mode_t)cfg->proto_mode;
        return OS_RF_OK;
    }
    /* T1 is 100 kchip/s at +-50 kHz, C1 100 kbps at +-45 kHz: one setting. */
    out->kind = BOARD_RADIO_RX_PACKET;
    out->mod = BOARD_RADIO_MOD_FSK;
    out->bitrate = 100000u;
    out->deviation_hz = 50000u;
    out->sync[0] = (uint8_t)(OS_RF_WMBUS_SYNC >> 8);
    out->sync[1] = (uint8_t)OS_RF_WMBUS_SYNC;
    out->sync_bits = 16;
    out->length = caps->packet_max;
    *decode = both ? (1u << OS_RF_WMBUS_T1) | (1u << OS_RF_WMBUS_C1) : 1u << cfg->proto_mode;
    return OS_RF_OK;
}

static os_rf_err_t check_pulses(
    const board_radio_caps_t *caps, const os_rf_cfg_t *cfg, uint32_t ring, board_radio_rx_cfg_t *out)
{
    if ((unsigned)cfg->pulse_mod > 31u || !(caps->pulse_mods & (1u << cfg->pulse_mod))) {
        return OS_RF_E_MODE;
    }
    if (!in_band(caps, cfg->freq_hz)) {
        return OS_RF_E_FREQ;
    }
    if (cfg->bw_hz > caps->bw_max) {
        return OS_RF_E_BW;
    }
    if (cfg->deviation_hz > caps->deviation_max) {
        return OS_RF_E_DEVIATION;
    }
    if ((cfg->pulse_gap_us &&
            (cfg->pulse_gap_us < OS_RF_PULSE_GAP_MIN || cfg->pulse_gap_us > OS_RF_PULSE_GAP_MAX)) ||
        cfg->pulse_squelch_db > OS_RF_PULSE_SQUELCH_MAX || cfg->pulse_min_us > OS_RF_PULSE_MIN_MAX ||
        (cfg->pulse_max &&
            (cfg->pulse_max < OS_RF_PULSE_RUNS_MIN || cfg->pulse_max > OS_RF_PULSE_RUNS_MAX))) {
        return OS_RF_E_PULSE;
    }
    /* The longest record has to fit, with its header, or it never would. */
    const uint32_t runs = cfg->pulse_max ? cfg->pulse_max : OS_RF_PULSE_RUNS_DEFAULT;
    if (ring < runs * 4u + 2u * (uint32_t)sizeof(os_rf_rec_t)) {
        return OS_RF_E_ARG;
    }
    out->kind = BOARD_RADIO_RX_PULSES;
    out->freq_hz = cfg->freq_hz;
    out->bw_hz = cfg->bw_hz;
    out->deviation_hz = cfg->deviation_hz;
    out->pulse_mod = (board_radio_pulse_mod_t)cfg->pulse_mod;
    return OS_RF_OK;
}

static os_rf_err_t check_lora(
    const board_radio_caps_t *caps, const os_rf_cfg_t *cfg, board_radio_rx_cfg_t *out)
{
    if (!caps->lora_sfs) {
        return OS_RF_E_MODE;
    }
    if (!in_band(caps, cfg->freq_hz)) {
        return OS_RF_E_FREQ;
    }
    const uint32_t bw = cfg->bw_hz ? cfg->bw_hz : OS_RF_LORA_BW_DEFAULT;
    bool bw_ok = false;
    for (uint8_t i = 0; i < caps->lora_bw_count; i++) {
        bw_ok = bw_ok || caps->lora_bw_hz[i] == bw;
    }
    if (!bw_ok) {
        return OS_RF_E_BW;
    }
    if (!board_radio_lora_sfs_ok(caps, cfg->lora_sfs, bw)) {
        return OS_RF_E_SF;
    }
    if (cfg->sync_bits != 8u) {
        return OS_RF_E_SYNC;
    }
    out->kind = BOARD_RADIO_RX_LORA;
    out->freq_hz = cfg->freq_hz;
    out->bw_hz = bw;
    out->sync[0] = cfg->sync[0];
    out->sync_bits = 8;
    out->lora_sfs = cfg->lora_sfs;
    out->lora_preamble = cfg->lora_preamble ? cfg->lora_preamble : OS_RF_LORA_PREAMBLE_DEFAULT;
    out->lora_invert_iq = cfg->lora_invert_iq != 0;
    return OS_RF_OK;
}

static os_rf_err_t check_packet(
    const board_radio_caps_t *caps, const os_rf_cfg_t *cfg, board_radio_rx_cfg_t *out)
{
    if (!in_band(caps, cfg->freq_hz)) {
        return OS_RF_E_FREQ;
    }
    if ((unsigned)cfg->mod > 31u || !(caps->mods & (1u << cfg->mod))) {
        return OS_RF_E_MODE;
    }
    if (cfg->bitrate < caps->bitrate_min || cfg->bitrate > caps->bitrate_max) {
        return OS_RF_E_BITRATE;
    }
    if (cfg->deviation_hz == 0 || cfg->deviation_hz > caps->deviation_max) {
        return OS_RF_E_DEVIATION;
    }
    const uint32_t bw = cfg->bw_hz ? cfg->bw_hz : board_radio_auto_bw(cfg->bitrate, cfg->deviation_hz);
    if (bw > caps->bw_max) {
        return OS_RF_E_BW;
    }
    if (cfg->sync_bits % 8u || cfg->sync_bits < caps->sync_bits_min || cfg->sync_bits > caps->sync_bits_max) {
        return OS_RF_E_SYNC;
    }
    if (cfg->length == 0 || cfg->length > caps->packet_max) {
        return OS_RF_E_LENGTH;
    }
    out->kind = BOARD_RADIO_RX_PACKET;
    out->freq_hz = cfg->freq_hz;
    out->bw_hz = cfg->bw_hz;
    out->mod = (board_radio_mod_t)cfg->mod;
    out->bitrate = cfg->bitrate;
    out->deviation_hz = cfg->deviation_hz;
    memcpy(out->sync, cfg->sync, sizeof out->sync);
    out->sync_bits = cfg->sync_bits;
    out->length = cfg->length;
    return OS_RF_OK;
}

os_rf_err_t os_rf_iq_slots(const os_rf_cfg_t *cfg, uint32_t *slots)
{
    if (cfg->ring_bytes && (cfg->ring_bytes < OS_RF_RING_MIN || cfg->ring_bytes > OS_RF_RING_MAX)) {
        return OS_RF_E_ARG;
    }
    const uint32_t burst = cfg->iq_samples * 4u;
    uint32_t ring = cfg->ring_bytes;
    if (ring == 0) {
        ring = 4u * burst;
        ring = ring < OS_RF_RING_DEFAULT ? OS_RF_RING_DEFAULT : ring;
        ring = ring > OS_RF_RING_MAX ? OS_RF_RING_MAX : ring;
    }
    const uint32_t n = ring / burst;
    *slots = n > OS_RF_IQ_SLOTS_MAX ? OS_RF_IQ_SLOTS_MAX : n;
    return n ? OS_RF_OK : OS_RF_E_SAMPLES;
}

os_rf_err_t os_rf_cut_check(const board_radio_caps_t *caps, const os_rf_cfg_t *cfg, uint32_t *slots)
{
    if (cfg->mode != OS_RF_IQ || !caps->iq) {
        return OS_RF_E_MODE;
    }
    if (!in_band(caps, cfg->freq_hz)) {
        return OS_RF_E_FREQ;
    }
    if (cfg->iq_rate_hz != OS_RF_CUT_RATE_HZ) {
        return OS_RF_E_RATE;
    }
    if (cfg->iq_gain > BOARD_IQ_GAIN_MAX) {
        return OS_RF_E_GAIN;
    }
    if (cfg->iq_samples == 0 || cfg->iq_samples > OS_RF_CUT_SAMPLES_MAX) {
        return OS_RF_E_SAMPLES;
    }
    return os_rf_iq_slots(cfg, slots);
}

os_rf_err_t os_rf_check(const board_radio_caps_t *caps, const os_rf_cfg_t *cfg, board_radio_rx_cfg_t *out,
    uint32_t *ring_bytes, uint32_t *decode)
{
    memset(out, 0, sizeof *out);
    *decode = 0;
    const uint32_t ring = cfg->ring_bytes ? cfg->ring_bytes : OS_RF_RING_DEFAULT;
    if (ring < OS_RF_RING_MIN || ring > OS_RF_RING_MAX) {
        return OS_RF_E_ARG;
    }
    os_rf_err_t e = OS_RF_E_MODE;
    if (cfg->mode == OS_RF_FRAME) {
        e = check_frame(caps, cfg, out, decode);
    } else if (cfg->mode == OS_RF_PULSES) {
        e = check_pulses(caps, cfg, ring, out);
    } else if (cfg->mode == OS_RF_PACKET) {
        e = check_packet(caps, cfg, out);
    } else if (cfg->mode == OS_RF_LORA) {
        e = check_lora(caps, cfg, out);
    }
    if (e == OS_RF_OK) {
        *ring_bytes = ring;
    }
    return e;
}
