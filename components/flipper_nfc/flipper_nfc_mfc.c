/* Flipper-backed MIFARE Classic read. See include/flipper_nfc_mfc.h and
 * docs/FLIPPER-NFC-PORT.md (layer 4).
 *
 * The dictionary sweep: for each sector, try each key as A then B via the
 * mf_classic *sync* poller. A working key is recorded and its sector's blocks
 * read (enciphered transport + Crypto1 are Flipper's). This is the exact job
 * board_nfc's RFAL path did, but on the transport that the pivot adopted. */
#include "flipper_nfc_mfc.h"

#include "furi_hal_nfc_i.h" /* FuriHalNfc, event globals, deinit_gpio_isr */

#include <nfc/nfc.h>
#include <nfc/protocols/mf_classic/mf_classic.h>
#include <nfc/protocols/mf_classic/mf_classic_poller_sync.h>

#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"

static const char* TAG = "flipper_mfc";

/* How long to wait for a card to be presented before giving up. Each detect is
 * one activation attempt (field on, poll, off); the delay paces the retries. */
#define MFC_DETECT_TRIES 100
#define MFC_DETECT_DELAY_MS 50

/* furi_hal_nfc_event lives in flipper_hal_nfc_event.c; there is no event_free. */
extern FuriHalNfcEventInternal* furi_hal_nfc_event;

/* Undo furi_hal_nfc_init so the next call (or RFAL) starts clean. init() leaves
 * the chip in low power with the ISR/timers already torn down and the mutex
 * released-but-allocated; free the mutex and event object and null them so a
 * subsequent furi_hal_nfc_init passes its `mutex == NULL` check. Port addition;
 * upstream Flipper inits the HAL once at boot and never tears it down. */
static void mfc_flipper_hal_deinit(void) {
    furi_hal_nfc_deinit_gpio_isr(); /* defensive: normally already off */
    if(furi_hal_nfc_event != NULL) {
        free(furi_hal_nfc_event);
        furi_hal_nfc_event = NULL;
    }
    if(furi_hal_nfc.mutex != NULL) {
        furi_mutex_free(furi_hal_nfc.mutex);
        furi_hal_nfc.mutex = NULL;
    }
}

static bool mfc_stopped(const flipper_mfc_request_t* req) {
    return req->stop != NULL && *req->stop;
}

flipper_mfc_result_t flipper_mfc_read(const flipper_mfc_request_t* req) {
    /* Full HAL bring-up. This resets and configures the chip and verifies its ID
     * over the SPI bridge, and arms the GPIO26 ISR + esp_timers -- the first real
     * exercise of the ported transport on hardware. */
    FuriHalNfcError he = furi_hal_nfc_init();
    if(he != FuriHalNfcErrorNone) {
        ESP_LOGE(TAG, "furi_hal_nfc_init failed: %d", (int)he);
        mfc_flipper_hal_deinit();
        return FLIPPER_MFC_ERROR;
    }

    Nfc* nfc = nfc_alloc();

    /* Wait for a card to be presented (each try is one activation attempt). */
    MfClassicType type;
    MfClassicError me = MfClassicErrorNotPresent;
    for(int tries = 0; tries < MFC_DETECT_TRIES; tries++) {
        if(mfc_stopped(req)) {
            nfc_free(nfc);
            mfc_flipper_hal_deinit();
            return FLIPPER_MFC_ERROR;
        }
        me = mf_classic_poller_sync_detect_type(nfc, &type);
        if(me == MfClassicErrorNone) break;
        vTaskDelay(pdMS_TO_TICKS(MFC_DETECT_DELAY_MS));
    }
    if(me != MfClassicErrorNone) {
        ESP_LOGW(TAG, "detect_type: %d (no card, or not a Classic)", (int)me);
        nfc_free(nfc);
        mfc_flipper_hal_deinit();
        return FLIPPER_MFC_NOCARD;
    }

    uint8_t sectors = mf_classic_get_total_sectors_num(type);
    if(sectors > req->sectors) sectors = req->sectors;
    ESP_LOGI(TAG, "MIFARE Classic detected: type=%d, %u sectors", (int)type, sectors);

    uint8_t opened = 0;
    for(uint8_t sec = 0; sec < sectors && !mfc_stopped(req); sec++) {
        if(req->cur_sector) *req->cur_sector = sec;
        const uint8_t blk0 = mf_classic_get_first_block_num_of_sector(sec);
        const uint8_t nblk = mf_classic_get_blocks_num_in_sector(sec);
        bool got_a = false, got_b = false;

        for(uint16_t ki = 0; ki < req->nkeys && !mfc_stopped(req) && !(got_a && got_b); ki++) {
            if(req->key_index) *req->key_index = ki;

            MfClassicKey key;
            memcpy(key.data, req->keys + (size_t)ki * MF_CLASSIC_KEY_SIZE, MF_CLASSIC_KEY_SIZE);

            for(int kt = 0; kt < 2 && !mfc_stopped(req); kt++) {
                const bool key_b = (kt == 1);
                if(key_b ? got_b : got_a) continue;
                const MfClassicKeyType ktype = key_b ? MfClassicKeyTypeB : MfClassicKeyTypeA;

                MfClassicError ae = mf_classic_poller_sync_auth(nfc, blk0, &key, ktype, NULL);
                /* A card's first activation after field-on can time out; that is
                 * transient (a wrong key answers with Auth), so retry once before
                 * writing the key off -- otherwise a sector whose only working
                 * key lands on that first attempt would be missed. */
                if(ae == MfClassicErrorTimeout || ae == MfClassicErrorNotPresent) {
                    ae = mf_classic_poller_sync_auth(nfc, blk0, &key, ktype, NULL);
                }
                if(ae != MfClassicErrorNone) continue;

                if(key_b) {
                    memcpy(req->key_b[sec], key.data, MF_CLASSIC_KEY_SIZE);
                    *req->found_b |= (1ull << sec);
                    got_b = true;
                } else {
                    memcpy(req->key_a[sec], key.data, MF_CLASSIC_KEY_SIZE);
                    *req->found_a |= (1ull << sec);
                    got_a = true;
                }

                for(uint8_t b = 0; b < nblk; b++) {
                    MfClassicBlock blk;
                    if(mf_classic_poller_sync_read_block(
                           nfc, (uint8_t)(blk0 + b), &key, ktype, &blk) == MfClassicErrorNone) {
                        memcpy(
                            &req->dump[(size_t)(blk0 + b) * MF_CLASSIC_BLOCK_SIZE],
                            blk.data,
                            MF_CLASSIC_BLOCK_SIZE);
                    }
                }
            }
        }

        if(got_a || got_b) {
            opened++;
            if(req->opened) *req->opened = opened;
        }
    }

    ESP_LOGI(TAG, "done: %u/%u sectors opened", opened, sectors);

    nfc_free(nfc);
    mfc_flipper_hal_deinit();
    return mfc_stopped(req) ? FLIPPER_MFC_ERROR : FLIPPER_MFC_DONE;
}
