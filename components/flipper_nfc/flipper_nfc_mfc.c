/* Flipper-backed MIFARE Classic read. See include/flipper_nfc_mfc.h and
 * docs/FLIPPER-NFC-PORT.md (layer 4).
 *
 * Runs Flipper's async Standard dictionary attack (its own state machine, crypto
 * and key-reuse optimisation) in ONE poller session -- the field stays up for
 * the whole sweep, which is the speed win over cycling it per key. We only supply
 * keys: the poller asks "give me the next key" and we answer from the caller's
 * dictionary. Enhanced/nested mode is deliberately NOT used (it needs the
 * SD-backed storage/keys_dict, still stubbed -- that is Phase 3b). */
#include "flipper_nfc_mfc.h"

#include "furi_hal_nfc_i.h" /* FuriHalNfc, event globals, deinit_gpio_isr */

#include <nfc/nfc.h>
#include <nfc/nfc_poller.h>
#include <nfc/protocols/mf_classic/mf_classic.h>
#include <nfc/protocols/mf_classic/mf_classic_poller.h>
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

/* Thread flag: the poller callback (worker thread) signals the caller thread. */
#define MFC_DICT_COMPLETE (1UL << 0)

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

/* Callback context: the caller's request, the seed data the poller works on, and
 * our position in the dictionary for the sector currently being attacked. */
typedef struct {
    const flipper_mfc_request_t* req;
    MfClassicData* data;
    uint16_t key_pos; /* next key index to hand out for the current sector */
    FuriThreadId caller;
    MfClassicError error;
} MfcDictAttackCtx;

static NfcCommand mfc_dict_callback(NfcGenericEvent event, void* context) {
    MfcDictAttackCtx* ctx = context;
    MfClassicPollerEvent* mfc = event.event_data;
    const flipper_mfc_request_t* req = ctx->req;
    NfcCommand command = NfcCommandContinue;

    switch(mfc->type) {
    case MfClassicPollerEventTypeRequestMode:
        /* Standard = pure dictionary, no nested/backdoor (which need storage). */
        mfc->data->poller_mode.mode = MfClassicPollerModeDictAttackStandard;
        mfc->data->poller_mode.data = ctx->data;
        break;

    case MfClassicPollerEventTypeRequestKey:
        if(ctx->key_pos < req->nkeys) {
            memcpy(
                mfc->data->key_request_data.key.data,
                req->keys + (size_t)ctx->key_pos * MF_CLASSIC_KEY_SIZE,
                MF_CLASSIC_KEY_SIZE);
            mfc->data->key_request_data.key_provided = true;
            ctx->key_pos++;
            if(req->key_index) *req->key_index = ctx->key_pos;
        } else {
            /* Dictionary exhausted for this sector; poller moves to the next. */
            mfc->data->key_request_data.key_provided = false;
        }
        break;

    case MfClassicPollerEventTypeNextSector:
        /* New sector: restart the dictionary from the top. */
        ctx->key_pos = 0;
        if(req->cur_sector) *req->cur_sector = mfc->data->next_sector_data.current_sector;
        if(req->key_index) *req->key_index = 0;
        break;

    case MfClassicPollerEventTypeKeyAttackNextSector:
        if(req->cur_sector) *req->cur_sector = mfc->data->key_attack_data.current_sector;
        break;

    case MfClassicPollerEventTypeDataUpdate:
        if(req->cur_sector) *req->cur_sector = mfc->data->data_update.current_sector;
        if(req->opened) *req->opened = mfc->data->data_update.sectors_read;
        break;

    case MfClassicPollerEventTypeSuccess:
    case MfClassicPollerEventTypeFail:
        ctx->error = (mfc->type == MfClassicPollerEventTypeSuccess) ? MfClassicErrorNone :
                                                                      mfc->data->error;
        furi_thread_flags_set(ctx->caller, MFC_DICT_COMPLETE);
        command = NfcCommandStop;
        break;

    default:
        break;
    }

    if(mfc_stopped(req)) {
        furi_thread_flags_set(ctx->caller, MFC_DICT_COMPLETE);
        command = NfcCommandStop;
    }

    return command;
}

/* Copy the poller's result (found keys + read blocks) into the caller's buffers. */
static uint8_t mfc_extract(const MfClassicData* data, const flipper_mfc_request_t* req) {
    const uint8_t sectors = mf_classic_get_total_sectors_num(data->type);
    uint8_t opened = 0;

    for(uint8_t sec = 0; sec < sectors && sec < req->sectors; sec++) {
        bool any = false;
        if(mf_classic_is_key_found(data, sec, MfClassicKeyTypeA)) {
            MfClassicKey key = mf_classic_get_key(data, sec, MfClassicKeyTypeA);
            memcpy(req->key_a[sec], key.data, MF_CLASSIC_KEY_SIZE);
            *req->found_a |= (1ull << sec);
            any = true;
        }
        if(mf_classic_is_key_found(data, sec, MfClassicKeyTypeB)) {
            MfClassicKey key = mf_classic_get_key(data, sec, MfClassicKeyTypeB);
            memcpy(req->key_b[sec], key.data, MF_CLASSIC_KEY_SIZE);
            *req->found_b |= (1ull << sec);
            any = true;
        }
        if(any) opened++;

        const uint8_t blk0 = mf_classic_get_first_block_num_of_sector(sec);
        const uint8_t nblk = mf_classic_get_blocks_num_in_sector(sec);
        for(uint8_t b = 0; b < nblk; b++) {
            const uint8_t blk = (uint8_t)(blk0 + b);
            if(mf_classic_is_block_read(data, blk)) {
                memcpy(
                    &req->dump[(size_t)blk * MF_CLASSIC_BLOCK_SIZE],
                    data->block[blk].data,
                    MF_CLASSIC_BLOCK_SIZE);
            }
        }
    }
    return opened;
}

flipper_mfc_result_t flipper_mfc_read(const flipper_mfc_request_t* req) {
    /* Full HAL bring-up. This resets and configures the chip and verifies its ID
     * over the SPI bridge, and arms the GPIO26 ISR + esp_timers. */
    FuriHalNfcError he = furi_hal_nfc_init();
    if(he != FuriHalNfcErrorNone) {
        ESP_LOGE(TAG, "furi_hal_nfc_init failed: %d", (int)he);
        mfc_flipper_hal_deinit();
        return FLIPPER_MFC_ERROR;
    }

    Nfc* nfc = nfc_alloc();

    /* Wait for a card, and learn its type (each try is one activation attempt).
     * The type seeds the dict-attack data so the extracted block/sector counts
     * are right. */
    MfClassicType type = MfClassicType1k;
    MfClassicError me = MfClassicErrorNotPresent;
    for(int tries = 0; tries < MFC_DETECT_TRIES && !mfc_stopped(req); tries++) {
        me = mf_classic_poller_sync_detect_type(nfc, &type);
        if(me == MfClassicErrorNone) break;
        vTaskDelay(pdMS_TO_TICKS(MFC_DETECT_DELAY_MS));
    }
    if(me != MfClassicErrorNone) {
        ESP_LOGW(TAG, "detect_type: %d (no card, or not a Classic)", (int)me);
        nfc_free(nfc);
        mfc_flipper_hal_deinit();
        return mfc_stopped(req) ? FLIPPER_MFC_ERROR : FLIPPER_MFC_NOCARD;
    }
    ESP_LOGI(
        TAG,
        "MIFARE Classic detected: type=%d, %u sectors; dictionary %u keys",
        (int)type,
        mf_classic_get_total_sectors_num(type),
        req->nkeys);

    /* One poller session runs the whole dictionary attack with the field up. */
    MfcDictAttackCtx ctx = {
        .req = req,
        .data = mf_classic_alloc(),
        .key_pos = 0,
        .caller = furi_thread_get_current_id(),
        .error = MfClassicErrorNone,
    };
    ctx.data->type = type;

    NfcPoller* poller = nfc_poller_alloc(nfc, NfcProtocolMfClassic);
    nfc_poller_start(poller, mfc_dict_callback, &ctx);
    furi_thread_flags_wait(MFC_DICT_COMPLETE, FuriFlagWaitAny, FuriWaitForever);
    furi_thread_flags_clear(MFC_DICT_COMPLETE);
    nfc_poller_stop(poller);

    const MfClassicData* result = (const MfClassicData*)nfc_poller_get_data(poller);
    uint8_t opened = mfc_extract(result, req);
    if(req->opened) *req->opened = opened;

    ESP_LOGI(TAG, "done: %u/%u sectors opened", opened, mf_classic_get_total_sectors_num(type));

    nfc_poller_free(poller);
    mf_classic_free(ctx.data);
    nfc_free(nfc);
    mfc_flipper_hal_deinit();

    if(mfc_stopped(req)) return FLIPPER_MFC_ERROR;
    return FLIPPER_MFC_DONE;
}
