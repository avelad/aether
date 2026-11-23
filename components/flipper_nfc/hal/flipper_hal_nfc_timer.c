/* NFC timers, ESP-IDF port of Flipper's furi_hal_nfc_timer.c.
 *
 * Two one-shot timers drive the poller's frame timing:
 *   - FWT (frame wait time): the maximum time to wait for a card's response.
 *   - BlockTx (frame delay time): the minimum guard time before the next TX.
 * Upstream these are STM32 hardware timers counting carrier cycles; here they are
 * esp_timer one-shots in microseconds. On expiry each raises its internal event
 * flag, which furi_hal_nfc_wait_event_common maps to the public NFC event. The
 * callbacks run in the esp_timer task (never an ISR), so setting the flag takes
 * the plain xEventGroupSetBits path in the Furi shim. */
#include "furi_hal_nfc_i.h"

#include "esp_timer.h"

/* FURI_HAL_NFC_CARRIER_HZ (13.56 MHz) comes from furi_hal_nfc.h; timer arguments
 * are counts of these carrier cycles. */

static esp_timer_handle_t s_timer_fwt;
static esp_timer_handle_t s_timer_block_tx;

static uint64_t furi_hal_nfc_timer_fc_to_us(uint32_t time_fc)
{
    return ((uint64_t)time_fc * 1000000ULL) / FURI_HAL_NFC_CARRIER_HZ;
}

static void furi_hal_nfc_timer_fwt_isr(void *context)
{
    (void)context;
    furi_hal_nfc_event_set(FuriHalNfcEventInternalTypeTimerFwtExpired);
}

static void furi_hal_nfc_timer_block_tx_isr(void *context)
{
    (void)context;
    furi_hal_nfc_event_set(FuriHalNfcEventInternalTypeTimerBlockTxExpired);
}

void furi_hal_nfc_timers_init(void)
{
    const esp_timer_create_args_t fwt_args = {
        .callback = furi_hal_nfc_timer_fwt_isr,
        .arg = NULL,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "nfc_fwt",
    };
    const esp_timer_create_args_t block_tx_args = {
        .callback = furi_hal_nfc_timer_block_tx_isr,
        .arg = NULL,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "nfc_block_tx",
    };
    esp_timer_create(&fwt_args, &s_timer_fwt);
    esp_timer_create(&block_tx_args, &s_timer_block_tx);
}

void furi_hal_nfc_timers_deinit(void)
{
    if (s_timer_fwt) {
        esp_timer_stop(s_timer_fwt);
        esp_timer_delete(s_timer_fwt);
        s_timer_fwt = NULL;
    }
    if (s_timer_block_tx) {
        esp_timer_stop(s_timer_block_tx);
        esp_timer_delete(s_timer_block_tx);
        s_timer_block_tx = NULL;
    }
}

void furi_hal_nfc_timer_fwt_start(uint32_t time_fc)
{
    /* Re-arm from a clean state; stop is a no-op if it was already idle. */
    esp_timer_stop(s_timer_fwt);
    esp_timer_start_once(s_timer_fwt, furi_hal_nfc_timer_fc_to_us(time_fc));
}

void furi_hal_nfc_timer_fwt_stop(void)
{
    esp_timer_stop(s_timer_fwt);
}

void furi_hal_nfc_timer_block_tx_start(uint32_t time_fc)
{
    esp_timer_stop(s_timer_block_tx);
    esp_timer_start_once(s_timer_block_tx, furi_hal_nfc_timer_fc_to_us(time_fc));
}

void furi_hal_nfc_timer_block_tx_start_us(uint32_t time_us)
{
    esp_timer_stop(s_timer_block_tx);
    esp_timer_start_once(s_timer_block_tx, time_us);
}

void furi_hal_nfc_timer_block_tx_stop(void)
{
    esp_timer_stop(s_timer_block_tx);
}

bool furi_hal_nfc_timer_block_tx_is_running(void)
{
    return esp_timer_is_active(s_timer_block_tx);
}
