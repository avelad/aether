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

#include "toolbox/hex.h" /* hex_char_to_uint8 */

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

/* Upper bound on the whole dictionary attack, so a card removed mid-read (or a
 * sector whose key is nowhere in the dictionary) cannot hang the NFC task. */
#define MFC_ATTACK_MAX_MS 60000

/* Thread flag: the poller callback (worker thread) signals the caller thread. */
#define MFC_DICT_COMPLETE (1UL << 0)

/* Flipper's ~2000-key MIFARE Classic dictionary, embedded in flash by the
 * component's EMBED_TXTFILES. Plain text: one 12-hex key per line, '#' comments.
 * We reuse it verbatim rather than maintain our own key list. */
extern const uint8_t mfc_dict_start[] asm("_binary_mf_classic_dict_nfc_start");
extern const uint8_t mfc_dict_end[] asm("_binary_mf_classic_dict_nfc_end");

/* Parse the next 6-byte key from the embedded dictionary at `p`. Returns the
 * position after that key's line (for the next call), or NULL when exhausted;
 * blank and '#'-comment lines are skipped. */
static const char* mfc_dict_next(const char* p, const char* end, uint8_t key[MF_CLASSIC_KEY_SIZE]) {
    while(p < end) {
        const char* nl = memchr(p, '\n', (size_t)(end - p));
        const char* line_end = nl ? nl : end;
        const char* next = nl ? nl + 1 : end;

        const char* s = p;
        while(s < line_end && (*s == ' ' || *s == '\t' || *s == '\r')) s++;

        p = next;
        if(s >= line_end || *s == '#') continue;
        if(line_end - s < 2 * MF_CLASSIC_KEY_SIZE) continue;

        uint8_t tmp[MF_CLASSIC_KEY_SIZE];
        bool ok = true;
        for(int i = 0; i < MF_CLASSIC_KEY_SIZE; i++) {
            if(!hex_char_to_uint8(s[2 * i], s[2 * i + 1], &tmp[i])) {
                ok = false;
                break;
            }
        }
        if(!ok) continue;

        memcpy(key, tmp, MF_CLASSIC_KEY_SIZE);
        return next;
    }
    return NULL;
}

/* furi_hal_nfc_event lives in flipper_hal_nfc_event.c; there is no event_free. */
extern FuriHalNfcEventInternal* furi_hal_nfc_event;

/* Undo furi_hal_nfc_init so the next call (or RFAL) starts clean. init() leaves
 * the chip in low power with the ISR/timers already torn down and the mutex
 * released-but-allocated; free the mutex and event object and null them so a
 * subsequent furi_hal_nfc_init passes its `mutex == NULL` check. Port addition;
 * upstream Flipper inits the HAL once at boot and never tears it down. Shared
 * with flipper_nfc_emu.c via flipper_nfc_port.h. */
void flipper_nfc_hal_deinit(void) {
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
    uint16_t key_pos; /* next index into the caller's user keys, this sector */
    const char* dict_cursor; /* position in the embedded Flipper dict, this sector */
    uint16_t dict_count; /* keys handed out from the embedded dict, this sector */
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
        /* The caller's user keys (keys.txt) first -- fewer and likelier -- then
         * stream Flipper's embedded dictionary. */
        if(ctx->key_pos < req->nkeys) {
            memcpy(
                mfc->data->key_request_data.key.data,
                req->keys + (size_t)ctx->key_pos * MF_CLASSIC_KEY_SIZE,
                MF_CLASSIC_KEY_SIZE);
            mfc->data->key_request_data.key_provided = true;
            ctx->key_pos++;
        } else {
            const char* next = mfc_dict_next(
                ctx->dict_cursor,
                (const char*)mfc_dict_end,
                mfc->data->key_request_data.key.data);
            if(next != NULL) {
                ctx->dict_cursor = next;
                ctx->dict_count++;
                mfc->data->key_request_data.key_provided = true;
            } else {
                /* Both sources exhausted for this sector; poller moves on. */
                mfc->data->key_request_data.key_provided = false;
            }
        }
        if(req->key_index) *req->key_index = (uint16_t)(ctx->key_pos + ctx->dict_count);
        break;

    case MfClassicPollerEventTypeNextSector:
        /* New sector: restart both key sources from the top. */
        ctx->key_pos = 0;
        ctx->dict_cursor = (const char*)mfc_dict_start;
        ctx->dict_count = 0;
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

/* Copy the poller's result (found keys + read blocks) into the caller's buffers.
 * Iterates the caller's sector count and checks per sector/block what the poller
 * actually found -- never data->type, which the seed forces and the detect pass
 * can get wrong (a marginally-coupled card mis-reads as Mini). */
static uint8_t mfc_extract(const MfClassicData* data, const flipper_mfc_request_t* req) {
    uint8_t opened = 0;

    for(uint8_t sec = 0; sec < req->sectors; sec++) {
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
        flipper_nfc_hal_deinit();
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
        flipper_nfc_hal_deinit();
        return mfc_stopped(req) ? FLIPPER_MFC_ERROR : FLIPPER_MFC_NOCARD;
    }
    ESP_LOGI(
        TAG,
        "MIFARE Classic detected: type=%d, %u sectors; %u user keys + embedded dict",
        (int)type,
        mf_classic_get_total_sectors_num(type),
        req->nkeys);

    /* One poller session runs the whole dictionary attack with the field up. */
    MfcDictAttackCtx ctx = {
        .req = req,
        .data = mf_classic_alloc(),
        .key_pos = 0,
        .dict_cursor = (const char*)mfc_dict_start,
        .dict_count = 0,
        .caller = furi_thread_get_current_id(),
        .error = MfClassicErrorNone,
    };
    ctx.data->type = type;

    NfcPoller* poller = nfc_poller_alloc(nfc, NfcProtocolMfClassic);
    nfc_poller_start(poller, mfc_dict_callback, &ctx);
    /* Wait for the attack to finish, but bounded: a card taken off the reader
     * mid-attack may never let the poller reach Success/Fail, and the read must
     * not wedge the NFC task. On timeout we stop and keep whatever was found. */
    for(uint32_t waited = 0; waited < MFC_ATTACK_MAX_MS; waited += 500) {
        uint32_t f = furi_thread_flags_wait(MFC_DICT_COMPLETE, FuriFlagWaitAny, 500);
        if(f == MFC_DICT_COMPLETE || mfc_stopped(req)) break;
    }
    furi_thread_flags_clear(MFC_DICT_COMPLETE);
    nfc_poller_stop(poller);

    const MfClassicData* result = (const MfClassicData*)nfc_poller_get_data(poller);
    uint8_t opened = mfc_extract(result, req);
    if(req->opened) *req->opened = opened;

    ESP_LOGI(TAG, "done: %u/%u sectors opened", opened, req->sectors);

    nfc_poller_free(poller);
    mf_classic_free(ctx.data);
    nfc_free(nfc);
    flipper_nfc_hal_deinit();

    if(mfc_stopped(req)) return FLIPPER_MFC_ERROR;
    return FLIPPER_MFC_DONE;
}

static bool mfc_write_stopped(const flipper_mfc_write_request_t* req) {
    return req->stop != NULL && *req->stop;
}

flipper_mfc_write_result_t flipper_mfc_write(const flipper_mfc_write_request_t* req) {
    FuriHalNfcError he = furi_hal_nfc_init();
    if(he != FuriHalNfcErrorNone) {
        ESP_LOGE(TAG, "write: furi_hal_nfc_init failed: %d", (int)he);
        flipper_nfc_hal_deinit();
        return FLIPPER_MFC_W_ERROR;
    }

    Nfc* nfc = nfc_alloc();

    /* Wait for the target card (and confirm it is a Classic). */
    MfClassicType type = MfClassicType1k;
    MfClassicError me = MfClassicErrorNotPresent;
    for(int tries = 0; tries < MFC_DETECT_TRIES && !mfc_write_stopped(req); tries++) {
        me = mf_classic_poller_sync_detect_type(nfc, &type);
        if(me == MfClassicErrorNone) break;
        vTaskDelay(pdMS_TO_TICKS(MFC_DETECT_DELAY_MS));
    }
    if(me != MfClassicErrorNone) {
        nfc_free(nfc);
        flipper_nfc_hal_deinit();
        return mfc_write_stopped(req) ? FLIPPER_MFC_W_ERROR : FLIPPER_MFC_W_NOCARD;
    }

    /* Count the writable data blocks up front (all blocks minus each sector's
     * trailer, minus the manufacturer block 0) so progress is meaningful. */
    uint16_t total = 0;
    for(uint8_t sec = 0; sec < req->sectors; sec++) {
        const uint8_t blk0 = mf_classic_get_first_block_num_of_sector(sec);
        const uint8_t nblk = mf_classic_get_blocks_num_in_sector(sec);
        for(uint8_t b = 0; b < nblk - 1; b++)
            if(blk0 + b != 0) total++;
    }
    if(total == 0) total = 1;

    uint16_t done = 0, written = 0;
    for(uint8_t sec = 0; sec < req->sectors && !mfc_write_stopped(req); sec++) {
        const uint8_t blk0 = mf_classic_get_first_block_num_of_sector(sec);
        const uint8_t nblk = mf_classic_get_blocks_num_in_sector(sec);

        /* Keys as the read left them in this sector's trailer. */
        const uint8_t* tr = req->dump + (size_t)(blk0 + nblk - 1) * MF_CLASSIC_BLOCK_SIZE;
        MfClassicKey key_a, key_b;
        memcpy(key_a.data, tr, MF_CLASSIC_KEY_SIZE);
        memcpy(key_b.data, tr + 10, MF_CLASSIC_KEY_SIZE);

        for(uint8_t b = 0; b < nblk - 1 && !mfc_write_stopped(req); b++) {
            const uint8_t blk = (uint8_t)(blk0 + b);
            if(blk == 0) continue; /* manufacturer block: read-only on real cards */

            MfClassicBlock data;
            memcpy(data.data, req->dump + (size_t)blk * MF_CLASSIC_BLOCK_SIZE, MF_CLASSIC_BLOCK_SIZE);

            /* Try key A, then key B -- whichever the access bits let write. */
            MfClassicError e =
                mf_classic_poller_sync_write_block(nfc, blk, &key_a, MfClassicKeyTypeA, &data);
            if(e != MfClassicErrorNone)
                e = mf_classic_poller_sync_write_block(nfc, blk, &key_b, MfClassicKeyTypeB, &data);
            if(e == MfClassicErrorNone) written++;

            done++;
            if(req->pct) *req->pct = (int)((uint32_t)done * 100 / total);
        }
    }

    ESP_LOGI(TAG, "write: %u/%u data blocks written", written, done);

    nfc_free(nfc);
    flipper_nfc_hal_deinit();

    if(mfc_write_stopped(req)) return FLIPPER_MFC_W_ERROR;
    return written > 0 ? FLIPPER_MFC_W_DONE : FLIPPER_MFC_W_ERROR;
}
