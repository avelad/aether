/* NFC-F passive target configuration follows Flipper's ST25R3916 HAL.
 * Antenna tuning remains owned by the common HAL. The chip handles the
 * wildcard polling response from PT memory and transmits data via FIFO. */
#include "furi_hal_nfc_i.h"
#include "furi_hal_nfc_tech_i.h"
#include <string.h>

static FuriHalNfcError listener_init(const FuriHalSpiBusHandle *handle)
{
    st25r3916_write_reg(handle, ST25R3916_REG_OP_CONTROL,
        ST25R3916_REG_OP_CONTROL_en | ST25R3916_REG_OP_CONTROL_rx_en |
            ST25R3916_REG_OP_CONTROL_en_fd_auto_efd);
    st25r3916_write_reg(handle, ST25R3916_REG_MODE,
        ST25R3916_REG_MODE_targ_targ | ST25R3916_REG_MODE_om2 | ST25R3916_REG_MODE_tr_am);
    st25r3916_write_reg(handle, ST25R3916_REG_BIT_RATE,
        ST25R3916_REG_BIT_RATE_txrate_212 | ST25R3916_REG_BIT_RATE_rxrate_212);
    st25r3916_write_reg(
        handle, ST25R3916_REG_RX_CONF1, ST25R3916_REG_RX_CONF1_lp0 | ST25R3916_REG_RX_CONF1_hz_12_80khz);
    st25r3916_write_reg(handle, ST25R3916_REG_RX_CONF2,
        ST25R3916_REG_RX_CONF2_agc6_3 | ST25R3916_REG_RX_CONF2_agc_m | ST25R3916_REG_RX_CONF2_agc_en |
            ST25R3916_REG_RX_CONF2_sqm_dyn);
    st25r3916_write_reg(handle, ST25R3916_REG_RX_CONF3, 0);
    st25r3916_write_reg(handle, ST25R3916_REG_RX_CONF4, 0);
    st25r3916_change_reg_bits(handle, ST25R3916_REG_TX_DRIVER, ST25R3916_REG_TX_DRIVER_am_mod_mask,
        ST25R3916_REG_TX_DRIVER_am_mod_40percent);
    st25r3916_write_reg(handle, ST25R3916_REG_CORR_CONF1,
        ST25R3916_REG_CORR_CONF1_corr_s6 | ST25R3916_REG_CORR_CONF1_corr_s4 |
            ST25R3916_REG_CORR_CONF1_corr_s2);
    st25r3916_write_reg(handle, ST25R3916_REG_CORR_CONF2, 0);
    st25r3916_write_reg(handle, ST25R3916_REG_MASK_RX_TIMER, 2);
    st25r3916_direct_cmd(handle, ST25R3916_CMD_STOP);
    st25r3916_get_irq(handle);
    st25r3916_write_reg(handle, ST25R3916_REG_PASSIVE_TARGET,
        ST25R3916_REG_PASSIVE_TARGET_d_106_ac_a | ST25R3916_REG_PASSIVE_TARGET_d_ac_ap2p |
            ST25R3916_REG_PASSIVE_TARGET_fdel_1);
    st25r3916_mask_irq(handle, ~(ST25R3916_IRQ_MASK_TXE | ST25R3916_IRQ_MASK_RXE | ST25R3916_IRQ_MASK_EON |
                                   ST25R3916_IRQ_MASK_EOF | ST25R3916_IRQ_MASK_WU_F));
    return FuriHalNfcErrorNone;
}

static FuriHalNfcError listener_idle(const FuriHalSpiBusHandle *handle)
{
    st25r3916_direct_cmd(handle, ST25R3916_CMD_GOTO_SENSE);
    return FuriHalNfcErrorNone;
}

static FuriHalNfcError listener_deinit(const FuriHalSpiBusHandle *handle)
{
    (void)handle;
    return FuriHalNfcErrorNone;
}

FuriHalNfcError furi_hal_nfc_felica_listener_set_sensf_res_data(
    const uint8_t *idm, uint8_t idm_len, const uint8_t *pmm, uint8_t pmm_len, uint16_t sys_code)
{
    if (!idm || !pmm || idm_len != 8 || pmm_len != 8) {
        return FuriHalNfcErrorDataFormat;
    }
    uint8_t memory[21] = {(uint8_t)sys_code, (uint8_t)(sys_code >> 8), 1};
    memcpy(memory + 3, idm, 8);
    memcpy(memory + 11, pmm, 8);
    memory[20] = 0x83;
    const FuriHalSpiBusHandle *handle = &furi_hal_spi_bus_handle_nfc;
    st25r3916_write_ptf_mem(handle, memory, sizeof memory);
    return listener_idle(handle);
}

const FuriHalNfcTechBase furi_hal_nfc_felica = {
    .listener =
        {
            .init = listener_init,
            .deinit = listener_deinit,
            .wait_event = furi_hal_nfc_wait_event_common,
            .tx = furi_hal_nfc_common_fifo_tx,
            .rx = furi_hal_nfc_common_fifo_rx,
            .sleep = listener_idle,
            .idle = listener_idle,
        },
};
