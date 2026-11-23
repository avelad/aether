/* ISO15693 listener seam. Register values follow Flipper's pinned ST25R3916
 * HAL; GPIO demodulation and RMT replace STM32 signal_reader/digital_signal. */
#include "furi_hal_nfc_i.h"
#include "furi_hal_nfc_tech_i.h"
#include "flipper_nfc_v_signal.h"

static uint8_t s_rx[NFC_V_FRAME_MAX];
static size_t s_length;
static FuriHalNfcError listener_init(const FuriHalSpiBusHandle *h)
{
    st25r3916_change_reg_bits(h, ST25R3916_REG_MODE, ST25R3916_REG_MODE_om_mask | ST25R3916_REG_MODE_tr_am,
        ST25R3916_REG_MODE_om_targ_nfca | ST25R3916_REG_MODE_tr_am_ook);
    st25r3916_change_reg_bits(
        h, ST25R3916_REG_OP_CONTROL, ST25R3916_REG_OP_CONTROL_rx_en, ST25R3916_REG_OP_CONTROL_rx_en);
    st25r3916_change_reg_bits(h, ST25R3916_REG_MODE, ST25R3916_REG_MODE_targ, ST25R3916_REG_MODE_targ_targ);
    st25r3916_write_reg(h, ST25R3916_REG_RX_CONF1,
        ST25R3916_REG_RX_CONF1_z12k | ST25R3916_REG_RX_CONF1_h80 | ST25R3916_REG_RX_CONF1_lp_600khz);
    st25r3916_write_reg(h, ST25R3916_REG_RX_CONF2,
        ST25R3916_REG_RX_CONF2_agc6_3 | ST25R3916_REG_RX_CONF2_agc_m | ST25R3916_REG_RX_CONF2_agc_en |
            ST25R3916_REG_RX_CONF2_sqm_dyn);
    st25r3916_write_reg(h, ST25R3916_REG_RX_CONF3, 0);
    st25r3916_write_reg(h, ST25R3916_REG_RX_CONF4, 0);
    st25r3916_write_reg(h, ST25R3916_REG_CORR_CONF1,
        ST25R3916_REG_CORR_CONF1_corr_s0 | ST25R3916_REG_CORR_CONF1_corr_s1 |
            ST25R3916_REG_CORR_CONF1_corr_s4);
    st25r3916_write_reg(h, ST25R3916_REG_CORR_CONF2, ST25R3916_REG_CORR_CONF2_corr_s8);
    return FuriHalNfcErrorNone;
}
static FuriHalNfcError listener_deinit(const FuriHalSpiBusHandle *h)
{
    (void)h;
    flipper_nfc_v_signal_exit();
    return FuriHalNfcErrorNone;
}
static FuriHalNfcEvent wait_event(uint32_t timeout)
{
    if (!flipper_nfc_v_signal_enter() || !flipper_nfc_v_signal_arm()) {
        return FuriHalNfcEventAbortRequest;
    }
    const uint32_t mask =
        FuriHalNfcEventInternalTypeAbort | FuriHalNfcEventInternalTypeTransparentDataReceived;
    uint32_t flags = furi_thread_flags_wait(mask, FuriFlagWaitAny, timeout);
    if (flags == (uint32_t)FuriFlagErrorTimeout) {
        return FuriHalNfcEventTimeout;
    }
    if (flags & FuriHalNfcEventInternalTypeAbort) {
        return FuriHalNfcEventAbortRequest;
    }
    furi_thread_flags_clear(FuriHalNfcEventInternalTypeTransparentDataReceived);
    if (!flipper_nfc_v_signal_read(s_rx, sizeof s_rx, &s_length)) {
        return FuriHalNfcEventTimeout;
    }
    return FuriHalNfcEventRxEnd | FuriHalNfcEventListenerActive;
}
static FuriHalNfcError tx(const FuriHalSpiBusHandle *h, const uint8_t *data, size_t bits)
{
    (void)h;
    return bits % 8 || !flipper_nfc_v_signal_transmit(data, bits / 8, false) ? FuriHalNfcErrorCommunication
                                                                             : FuriHalNfcErrorNone;
}
static FuriHalNfcError rx(const FuriHalSpiBusHandle *h, uint8_t *data, size_t cap, size_t *bits)
{
    (void)h;
    if (cap < s_length) {
        return FuriHalNfcErrorBufferOverflow;
    }
    memcpy(data, s_rx, s_length);
    *bits = s_length * 8;
    return FuriHalNfcErrorNone;
}
static FuriHalNfcError idle(const FuriHalSpiBusHandle *h)
{
    (void)h;
    return FuriHalNfcErrorNone;
}
FuriHalNfcError furi_hal_nfc_iso15693_listener_tx_sof(void)
{
    return flipper_nfc_v_signal_transmit(NULL, 0, true) ? FuriHalNfcErrorNone : FuriHalNfcErrorCommunication;
}
const FuriHalNfcTechBase furi_hal_nfc_iso15693 = {
    .listener = {.init = listener_init,
        .deinit = listener_deinit,
        .wait_event = wait_event,
        .tx = tx,
        .rx = rx,
        .sleep = idle,
        .idle = idle},
};
