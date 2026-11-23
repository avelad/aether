#include "flipper_nfc_profile_keys.h"
/* Flipper-backed MIFARE Classic read. See include/flipper_nfc_mfc.h and
 * docs/apps/NFC.md (layer 4).
 *
 * Runs Flipper's async Standard dictionary attack (its own state machine, crypto
 * and key-reuse optimisation) in ONE poller session -- the field stays up for
 * the whole sweep, which is the speed win over cycling it per key. We only supply
 * keys: the poller asks "give me the next key" and we answer from the caller's
 * dictionary. Recovery adds authenticated nested collection, bounded offline
 * weak-nonce solving and an independent RF authentication of each candidate. */
#include "flipper_nfc_mfc.h"
#include "flipper_nfc_dictionary.h"
#include "flipper_mfc_restore.h"
#include "flipper_mfc_seed.h"
#include "flipper_mfc_recovery.h"
#include "flipper_nested_solver.h"
#include <bit_lib/bit_lib.h>
#include <nfc/protocols/mf_classic/mf_classic_poller_defs.h>
#include "nfc_memory.h"

#include "furi_hal_nfc_i.h" /* FuriHalNfc, event globals, deinit_gpio_isr */

#include <nfc/nfc.h>
#include <nfc/nfc_poller.h>
#include <nfc/protocols/mf_classic/mf_classic.h>
#include <nfc/protocols/mf_classic/mf_classic_poller.h>
#include <nfc/protocols/mf_classic/mf_classic_poller_i.h>
#include <nfc/protocols/mf_classic/mf_classic_poller_sync.h>

#include "toolbox/hex.h" /* hex_char_to_uint8 */

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <inttypes.h>
#include <unistd.h>
#include <ctype.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_log.h"

static const char *TAG = "flipper_mfc";

/* How long to wait for a card to be presented before giving up. Each detect is
 * one activation attempt (field on, poll, off); the delay paces the retries. */
#define MFC_DETECT_TRIES    100
#define MFC_DETECT_DELAY_MS 50

/* Upper bound on the whole dictionary attack, so a card removed mid-read (or a
 * sector whose key is nowhere in the dictionary) cannot hang the NFC task. */
#define MFC_ATTACK_MAX_MS 60000

/* Thread flag: the poller callback (worker thread) signals the caller thread. */
#define MFC_DICT_COMPLETE (1UL << 0)

/* Flipper's ~2000-key MIFARE Classic dictionary, embedded in flash by the
 * component's EMBED_TXTFILES. Plain text: one 12-hex key per line, '#' comments.
 * The embedded asset is unchanged. */
extern const uint8_t mfc_dict_start[] asm("_binary_mf_classic_dict_nfc_start");
extern const uint8_t mfc_dict_end[] asm("_binary_mf_classic_dict_nfc_end");

/* Parse the next 6-byte key from the embedded dictionary at `p`. Returns the
 * position after that key's line (for the next call), or NULL when exhausted;
 * blank and '#'-comment lines are skipped. */
static const char *mfc_dict_next(const char *p, const char *end, uint8_t key[MF_CLASSIC_KEY_SIZE])
{
    while (p < end) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        const char *line_end = nl ? nl : end;
        const char *next = nl ? nl + 1 : end;

        const char *s = p;
        while (s < line_end && (*s == ' ' || *s == '\t' || *s == '\r')) {
            s++;
        }

        p = next;
        if (s >= line_end || *s == '#') {
            continue;
        }
        if (line_end - s < 2 * MF_CLASSIC_KEY_SIZE) {
            continue;
        }

        uint8_t tmp[MF_CLASSIC_KEY_SIZE];
        bool ok = true;
        for (int i = 0; i < MF_CLASSIC_KEY_SIZE; i++) {
            if (!hex_char_to_uint8(s[2 * i], s[2 * i + 1], &tmp[i])) {
                ok = false;
                break;
            }
        }
        if (!ok) {
            continue;
        }

        memcpy(key, tmp, MF_CLASSIC_KEY_SIZE);
        return next;
    }
    return NULL;
}

/* furi_hal_nfc_event lives in flipper_hal_nfc_event.c; there is no event_free. */
extern FuriHalNfcEventInternal *furi_hal_nfc_event;

/* Undo furi_hal_nfc_init so the next call (or RFAL) starts clean. init() leaves
 * the chip in low power with the ISR/timers already torn down and the mutex
 * released-but-allocated; free the mutex and event object and null them so a
 * subsequent furi_hal_nfc_init passes its `mutex == NULL` check. Port addition;
 * upstream Flipper inits the HAL once at boot and never tears it down. Shared
 * with flipper_nfc_emu.c via flipper_nfc_port.h. */
void flipper_nfc_hal_deinit(void)
{
    furi_hal_nfc_deinit_gpio_isr(); /* defensive: normally already off */
    if (furi_hal_nfc_event != NULL) {
        free(furi_hal_nfc_event);
        furi_hal_nfc_event = NULL;
    }
    if (furi_hal_nfc.mutex != NULL) {
        furi_mutex_free(furi_hal_nfc.mutex);
        furi_hal_nfc.mutex = NULL;
    }
}

static bool mfc_stopped(const flipper_mfc_request_t *req)
{
    return req->stop != NULL && *req->stop;
}

/* Callback context: the caller's request, the seed data the poller works on, and
 * our position in the dictionary for the sector currently being attacked. */
typedef struct {
    const flipper_mfc_request_t *req;
    MfClassicData *data;
    uint16_t key_pos; /* next index into the caller's user keys, this sector */
    unsigned profile_key_pos, derived_key_pos, profile_sector;
    const char *dict_cursor; /* position in the embedded Flipper dict, this sector */
    uint16_t dict_count; /* keys handed out from the embedded dict, this sector */
    FuriThreadId caller;
    MfClassicError error;
    flipper_mfc_identity_t expected;
    char log_path[160];
    const MfClassicDeviceKeys *verify_keys;
    unsigned verify_index;
    bool recovery_started;
} MfcDictAttackCtx;

static NfcCommand dict_complete(MfcDictAttackCtx *ctx, MfClassicError error)
{
    ctx->error = error;
    furi_thread_flags_set(ctx->caller, MFC_DICT_COMPLETE);
    return NfcCommandStop;
}
static bool observed_matches(const MfcDictAttackCtx *ctx, const MfClassicData *observed)
{
    const Iso14443_3aData *iso = observed->iso14443_3a_data;
    if (observed->type >= MfClassicTypeNum ||
        mf_classic_get_total_sectors_num(observed->type) > ctx->req->sectors ||
        (ctx->verify_keys && observed->type != ctx->data->type)) {
        return false;
    }
    return !ctx->expected.uid_len || (ctx->expected.uid_len == iso->uid_len &&
                                         !memcmp(ctx->expected.uid, iso->uid, ctx->expected.uid_len));
}
/* Recovery resumes from what the caller already holds: its blocks and keys. */
static void recovery_seed(MfcDictAttackCtx *ctx, const MfClassicData *observed)
{
    const flipper_mfc_request_t *req = ctx->req;
    for (unsigned b = 0; b < mf_classic_get_total_block_num(observed->type); b++) {
        if (nfc_classic_valid(req->valid_blocks, b)) {
            MfClassicBlock block;
            memcpy(block.data, req->dump + b * 16, 16);
            mf_classic_set_block_read(ctx->data, b, &block);
        }
    }
    for (unsigned s = 0; s < *req->sectors_read; s++) {
        if (*req->found_a & (UINT64_C(1) << s)) {
            mf_classic_set_key_found(
                ctx->data, s, MfClassicKeyTypeA, bit_lib_bytes_to_num_be(req->key_a[s], 6));
        }
        if (*req->found_b & (UINT64_C(1) << s)) {
            mf_classic_set_key_found(
                ctx->data, s, MfClassicKeyTypeB, bit_lib_bytes_to_num_be(req->key_b[s], 6));
        }
    }
    const Iso14443_3aData *iso = observed->iso14443_3a_data;
    size_t at = (size_t)snprintf(ctx->log_path, sizeof ctx->log_path, "/sdcard/nfc/");
    for (unsigned i = 0; i < iso->uid_len; i++) {
        at += (size_t)snprintf(ctx->log_path + at, sizeof ctx->log_path - at, "%02X", iso->uid[i]);
    }
    snprintf(ctx->log_path + at, sizeof ctx->log_path - at, ".nested.log");
}
static NfcCommand on_request_mode(MfcDictAttackCtx *ctx, MfClassicPollerEvent *mfc, void *instance)
{
    const flipper_mfc_request_t *req = ctx->req;
    const MfClassicData *observed = mf_classic_poller.get_data(instance);
    mfc->data->poller_mode.mode = MfClassicPollerModeRead;
    mfc->data->poller_mode.data = ctx->data;
    if (!observed_matches(ctx, observed)) {
        return dict_complete(ctx, MfClassicErrorProtocol);
    }
    *req->sectors_read = mf_classic_get_total_sectors_num(observed->type);
    if (req->recover && !ctx->expected.uid_len) {
        ctx->expected.uid_len = observed->iso14443_3a_data->uid_len;
        memcpy(ctx->expected.uid, observed->iso14443_3a_data->uid, ctx->expected.uid_len);
    }
    if (ctx->verify_keys) {
        return NfcCommandContinue;
    }
    flipper_mfc_seed(ctx->data, observed);
    if (req->recover) {
        recovery_seed(ctx, observed);
        if (!ctx->recovery_started) {
            if (!flipper_mfc_recovery_begin(ctx->log_path, sizeof ctx->log_path, req->stop)) {
                return dict_complete(ctx, MfClassicErrorProtocol);
            }
            ctx->recovery_started = true;
        }
    }
    mfc->data->poller_mode.mode =
        req->recover ? MfClassicPollerModeDictAttackEnhanced : MfClassicPollerModeDictAttackStandard;
    mfc->data->poller_mode.data = ctx->data;
    return NfcCommandContinue;
}
/* Verification reads each candidate's sector with that candidate alone. */
static void on_read_sector(MfcDictAttackCtx *ctx, MfClassicPollerEvent *mfc, void *instance)
{
    const flipper_mfc_request_t *req = ctx->req;
    bool provided = false;
    while (ctx->verify_keys && ctx->verify_index < 2u * (*req->sectors_read)) {
        unsigned index = ctx->verify_index++;
        unsigned sector = index / 2;
        bool key_b = index & 1;
        uint64_t mask = key_b ? ctx->verify_keys->key_b_mask : ctx->verify_keys->key_a_mask;
        if (!(mask & (UINT64_C(1) << sector))) {
            continue;
        }
        mfc->data->read_sector_request_data.sector_num = sector;
        mfc->data->read_sector_request_data.key_type = key_b ? MfClassicKeyTypeB : MfClassicKeyTypeA;
        mfc->data->read_sector_request_data.key =
            key_b ? ctx->verify_keys->key_b[sector] : ctx->verify_keys->key_a[sector];
        /* A preceding Key-A read can expose Key B as plaintext. Clear the
         * candidate's map bit so only its own authentication can set it. */
        MfClassicData *verification = (MfClassicData *)mf_classic_poller.get_data(instance);
        if (key_b) {
            verification->key_b_mask &= ~(UINT64_C(1) << sector);
        } else {
            verification->key_a_mask &= ~(UINT64_C(1) << sector);
        }
        if (req->cur_sector) {
            *req->cur_sector = sector;
        }
        provided = true;
        break;
    }
    mfc->data->read_sector_request_data.key_provided = provided;
}
/* User keys first, then profile keys and the embedded dictionary. */
static void on_request_key(MfcDictAttackCtx *ctx, MfClassicPollerEvent *mfc)
{
    const flipper_mfc_request_t *req = ctx->req;
    uint8_t *out = mfc->data->key_request_data.key.data;
    const uint8_t *profile_key = NULL;
    if (ctx->data->type == MfClassicType1k || ctx->data->type == MfClassicType4k) {
        profile_key =
            flipper_nfc_dictionary_profile_key(ctx->data->type == MfClassicType4k, ctx->profile_key_pos);
    }
    bool provided = true;
    if (ctx->key_pos < req->nkeys) {
        memcpy(out, req->keys + (size_t)ctx->key_pos * MF_CLASSIC_KEY_SIZE, MF_CLASSIC_KEY_SIZE);
        ctx->key_pos++;
    } else if (flipper_nfc_profile_candidate(ctx->data->iso14443_3a_data->uid,
                   ctx->data->iso14443_3a_data->uid_len, mf_classic_get_total_block_num(ctx->data->type),
                   ctx->profile_sector, ctx->derived_key_pos, out)) {
        ctx->derived_key_pos++;
    } else if (profile_key) {
        memcpy(out, profile_key, MF_CLASSIC_KEY_SIZE);
        ctx->profile_key_pos++;
    } else {
        const char *next = mfc_dict_next(ctx->dict_cursor, (const char *)mfc_dict_end, out);
        /* NULL: all candidates for this sector have been tried. */
        provided = next != NULL;
        if (provided) {
            ctx->dict_cursor = next;
            ctx->dict_count++;
        }
    }
    mfc->data->key_request_data.key_provided = provided;
    if (req->key_index) {
        *req->key_index =
            (uint16_t)(ctx->key_pos + ctx->profile_key_pos + ctx->derived_key_pos + ctx->dict_count);
    }
}
/* Start the candidate lists again for the new sector. */
static void on_next_sector(MfcDictAttackCtx *ctx, const MfClassicPollerEvent *mfc)
{
    const flipper_mfc_request_t *req = ctx->req;
    ctx->key_pos = 0;
    ctx->profile_key_pos = ctx->derived_key_pos = 0;
    ctx->profile_sector = mfc->data->next_sector_data.current_sector;
    ctx->dict_cursor = (const char *)mfc_dict_start;
    ctx->dict_count = 0;
    if (req->cur_sector) {
        *req->cur_sector = mfc->data->next_sector_data.current_sector;
    }
    if (req->key_index) {
        *req->key_index = 0;
    }
}
static void on_data_update(const MfcDictAttackCtx *ctx, const MfClassicPollerEvent *mfc)
{
    const flipper_mfc_request_t *req = ctx->req;
    if (req->cur_sector) {
        *req->cur_sector = mfc->data->data_update.current_sector;
    }
    if (req->opened) {
        *req->opened = mfc->data->data_update.sectors_read;
    }
    if (!req->recover) {
        return;
    }
    if (req->phase && mfc->data->data_update.nested_phase != MfClassicNestedPhaseNone) {
        *req->phase = FLIPPER_MFC_PHASE_COLLECT;
    }
    if (req->external_required && mfc->data->data_update.prng_type == MfClassicPrngTypeHard) {
        *req->external_required = true;
    }
    unsigned nonces = flipper_mfc_recovery_nonces();
    if (req->nonces) {
        *req->nonces = nonces > UINT16_MAX ? UINT16_MAX : nonces;
    }
}
static NfcCommand mfc_dict_callback(NfcGenericEvent event, void *context)
{
    MfcDictAttackCtx *ctx = context;
    MfClassicPollerEvent *mfc = event.event_data;
    const flipper_mfc_request_t *req = ctx->req;
    NfcCommand command = NfcCommandContinue;

    switch (mfc->type) {
    case MfClassicPollerEventTypeRequestMode:
        command = on_request_mode(ctx, mfc, event.instance);
        break;
    case MfClassicPollerEventTypeRequestReadSector:
        on_read_sector(ctx, mfc, event.instance);
        break;
    case MfClassicPollerEventTypeRequestKey:
        on_request_key(ctx, mfc);
        break;
    case MfClassicPollerEventTypeNextSector:
        on_next_sector(ctx, mfc);
        break;
    case MfClassicPollerEventTypeKeyAttackNextSector:
        if (req->cur_sector) {
            *req->cur_sector = mfc->data->key_attack_data.current_sector;
        }
        break;
    case MfClassicPollerEventTypeDataUpdate:
        on_data_update(ctx, mfc);
        break;
    case MfClassicPollerEventTypeSuccess:
        command = dict_complete(ctx, MfClassicErrorNone);
        break;
    case MfClassicPollerEventTypeFail:
        command = dict_complete(
            ctx, mfc->data->error == MfClassicErrorNone ? MfClassicErrorProtocol : mfc->data->error);
        break;
    default:
        break;
    }

    if (mfc_stopped(req)) {
        furi_thread_flags_set(ctx->caller, MFC_DICT_COMPLETE);
        command = NfcCommandStop;
    }
    return command;
}

/* Copy the poller's result (found keys + read blocks) into the caller's buffers.
 * Iterates the layout observed at RequestMode, bounded by the caller's capacity,
 * and checks per sector/block what the poller actually found. */
static uint8_t mfc_extract(const MfClassicData *data, const flipper_mfc_request_t *req)
{
    uint8_t opened = 0;
    memset(req->valid_blocks, 0, 4 * sizeof(uint64_t));
    *req->found_a = 0;
    *req->found_b = 0;
    memset(req->key_a, 0, (size_t)req->sectors * 6);
    memset(req->key_b, 0, (size_t)req->sectors * 6);
    memset(req->dump, 0, (size_t)mf_classic_get_total_block_num(data->type) * 16);

    for (uint8_t sec = 0; sec < *req->sectors_read; sec++) {
        bool any = false;
        if (mf_classic_is_key_found(data, sec, MfClassicKeyTypeA)) {
            MfClassicKey key = mf_classic_get_key(data, sec, MfClassicKeyTypeA);
            memcpy(req->key_a[sec], key.data, MF_CLASSIC_KEY_SIZE);
            *req->found_a |= (1ull << sec);
            any = true;
        }
        if (mf_classic_is_key_found(data, sec, MfClassicKeyTypeB)) {
            MfClassicKey key = mf_classic_get_key(data, sec, MfClassicKeyTypeB);
            memcpy(req->key_b[sec], key.data, MF_CLASSIC_KEY_SIZE);
            *req->found_b |= (1ull << sec);
            any = true;
        }
        if (any) {
            opened++;
        }

        const uint8_t blk0 = mf_classic_get_first_block_num_of_sector(sec);
        const uint8_t nblk = mf_classic_get_blocks_num_in_sector(sec);
        for (uint8_t b = 0; b < nblk; b++) {
            const uint8_t blk = (uint8_t)(blk0 + b);
            if (mf_classic_is_block_read(data, blk)) {
                nfc_classic_mark(req->valid_blocks, blk);
                memcpy(&req->dump[(size_t)blk * MF_CLASSIC_BLOCK_SIZE], data->block[blk].data,
                    MF_CLASSIC_BLOCK_SIZE);
            }
        }
    }
    return opened;
}

static bool recovery_checkpoint(void *context, unsigned percent)
{
    const flipper_mfc_request_t *req = context;
    if (req->key_index) {
        *req->key_index = percent;
    }
    vTaskDelay(1);
    return !mfc_stopped(req);
}
static bool wait_for_poller(MfcDictAttackCtx *ctx, unsigned maximum)
{
    const flipper_mfc_request_t *req = ctx->req;
    for (unsigned waited = 0; waited < maximum; waited += 100) {
        if (furi_thread_flags_wait(MFC_DICT_COMPLETE, FuriFlagWaitAny, 100) == MFC_DICT_COMPLETE ||
            mfc_stopped(req)) {
            return true;
        }
    }
    return false;
}
typedef struct {
    unsigned sector;
    unsigned dist;
    char kind;
    uint32_t uid;
    uint32_t nt0;
    uint32_t ks0;
    uint32_t nt1;
    uint32_t ks1;
} nonce_line_t;
/* One nested-log line, whole: every field and nothing after the last. */
static bool nonce_line(const char *line, nonce_line_t *e)
{
    char par0[5];
    char par1[5];
    int used = 0;
    int count = sscanf(line,
        "Sec %u key %c cuid %8" SCNx32 " nt0 %8" SCNx32 " ks0 %8" SCNx32 " par0 %4[01] nt1 %8" SCNx32
        " ks1 %8" SCNx32 " par1 %4[01] dist %u %n",
        &e->sector, &e->kind, &e->uid, &e->nt0, &e->ks0, par0, &e->nt1, &e->ks1, par1, &e->dist, &used);
    if (count != 10 || (e->kind != 'A' && e->kind != 'B') || e->dist >= UINT16_MAX) {
        return false;
    }
    for (const char *p = line + used; *p; p++) {
        if (!isspace((unsigned char)*p)) {
            return false;
        }
    }
    return true;
}
static void solve_line(
    MfcDictAttackCtx *ctx, MfClassicDeviceKeys *candidates, const nonce_line_t *e, unsigned attempts[80])
{
    const flipper_mfc_request_t *req = ctx->req;
    bool b = e->kind == 'B';
    unsigned index = e->sector * 2 + b;
    uint64_t bit = UINT64_C(1) << e->sector;
    uint64_t known = b ? ctx->data->key_b_mask : ctx->data->key_a_mask;
    uint64_t proposed = b ? candidates->key_b_mask : candidates->key_a_mask;
    if ((known & bit) || (proposed & bit) || attempts[index]++ >= 3) {
        return;
    }
    if (req->phase) {
        *req->phase = FLIPPER_MFC_PHASE_COMPUTE;
    }
    if (req->cur_sector) {
        *req->cur_sector = e->sector;
    }
    uint8_t key[6];
    UBaseType_t priority = uxTaskPriorityGet(NULL);
    vTaskPrioritySet(NULL, 1);
    flipper_nested_result_t result = flipper_nested_solve(
        e->uid, e->nt0, e->ks0, e->nt1, e->ks1, key, req->stop, recovery_checkpoint, (void *)req);
    vTaskPrioritySet(NULL, priority);
    if (result == FLIPPER_NESTED_FOUND) {
        if (b) {
            candidates->key_b_mask |= bit;
            memcpy(candidates->key_b[e->sector].data, key, 6);
        } else {
            candidates->key_a_mask |= bit;
            memcpy(candidates->key_a[e->sector].data, key, 6);
        }
    } else if (result != FLIPPER_NESTED_CANCELLED && req->external_required) {
        *req->external_required = true;
    }
}
static void solve_log(MfcDictAttackCtx *ctx, FILE *log, MfClassicDeviceKeys *candidates)
{
    const flipper_mfc_request_t *req = ctx->req;
    uint32_t cuid = iso14443_3a_get_cuid(ctx->data->iso14443_3a_data);
    char line[256];
    unsigned attempts[80] = {0};
    unsigned lines = 0;
    UBaseType_t scan_priority = uxTaskPriorityGet(NULL);
    vTaskPrioritySet(NULL, 1);
    while (!mfc_stopped(req) && fgets(line, sizeof line, log)) {
        if ((++lines & 127) == 0) {
            vTaskDelay(1);
        }
        nonce_line_t e;
        if (nonce_line(line, &e) && e.uid == cuid && e.sector < *req->sectors_read) {
            solve_line(ctx, candidates, &e, attempts);
        }
    }
    vTaskPrioritySet(NULL, scan_priority);
}
/* Keep the candidates the card itself authenticated, and store each new key once. */
static void accept_verified(
    MfcDictAttackCtx *ctx, const MfClassicData *verified, const MfClassicDeviceKeys *candidates)
{
    const flipper_mfc_request_t *req = ctx->req;
    uint8_t written[80][6];
    unsigned nwritten = 0;
    for (unsigned index = 0; index < 2u * (*req->sectors_read); index++) {
        unsigned sector = index / 2;
        unsigned type = index & 1;
        uint64_t proposed = type ? candidates->key_b_mask : candidates->key_a_mask;
        if (!(proposed & (UINT64_C(1) << sector)) || !mf_classic_is_key_found(verified, sector, type)) {
            continue;
        }
        MfClassicKey key = mf_classic_get_key(verified, sector, type);
        const MfClassicKey *proposed_key = type ? &candidates->key_b[sector] : &candidates->key_a[sector];
        if (memcmp(key.data, proposed_key->data, 6) != 0) {
            continue;
        }
        mf_classic_set_key_found(ctx->data, sector, type, bit_lib_bytes_to_num_be(key.data, 6));
        if (req->recovered) {
            (*req->recovered)++;
        }
        bool duplicate = false;
        for (unsigned j = 0; j < nwritten; j++) {
            duplicate = duplicate || !memcmp(written[j], key.data, 6);
        }
        if (duplicate) {
            continue;
        }
        if (!flipper_nfc_dictionary_store_recovered(key.data)) {
            ctx->error = MfClassicErrorProtocol;
        } else {
            memcpy(written[nwritten++], key.data, 6);
        }
    }
    for (unsigned b = 0; b < mf_classic_get_total_block_num(verified->type); b++) {
        if (mf_classic_is_block_read(verified, b)) {
            MfClassicBlock block = verified->block[b];
            mf_classic_set_block_read(ctx->data, b, &block);
        }
    }
}
static void verify_candidates(Nfc *nfc, MfcDictAttackCtx *ctx, MfClassicDeviceKeys *candidates)
{
    const flipper_mfc_request_t *req = ctx->req;
    if (req->phase) {
        *req->phase = FLIPPER_MFC_PHASE_VERIFY;
    }
    ctx->verify_keys = candidates;
    ctx->verify_index = 0;
    ctx->error = MfClassicErrorNone;
    NfcPoller *poller = nfc_poller_alloc(nfc, NfcProtocolMfClassic);
    furi_thread_flags_clear(MFC_DICT_COMPLETE);
    nfc_poller_start(poller, mfc_dict_callback, ctx);
    bool completed = wait_for_poller(ctx, 60000);
    nfc_poller_stop(poller);
    if (!completed) {
        ctx->error = MfClassicErrorTimeout;
    }
    const MfClassicData *verified = nfc_poller_get_data(poller);
    const Iso14443_3aData *iso = verified->iso14443_3a_data;
    bool same = iso->uid_len == ctx->expected.uid_len && !memcmp(iso->uid, ctx->expected.uid, iso->uid_len);
    if (!mfc_stopped(req) && same && ctx->error == MfClassicErrorNone) {
        accept_verified(ctx, verified, candidates);
    }
    nfc_poller_free(poller);
    ctx->verify_keys = NULL;
}
static void recover_and_verify(Nfc *nfc, MfcDictAttackCtx *ctx)
{
    FILE *log = fopen(ctx->log_path, "r");
    if (!log) {
        return;
    }
    MfClassicDeviceKeys *candidates = calloc(1, sizeof *candidates);
    if (!candidates) {
        fclose(log);
        ctx->error = MfClassicErrorProtocol;
        return;
    }
    solve_log(ctx, log, candidates);
    fclose(log);
    if (!mfc_stopped(ctx->req) && (candidates->key_a_mask | candidates->key_b_mask)) {
        verify_candidates(nfc, ctx, candidates);
    }
    free(candidates);
}

flipper_mfc_result_t flipper_mfc_read(const flipper_mfc_request_t *req)
{
    if (req->phase) {
        *req->phase = FLIPPER_MFC_PHASE_DICTIONARY;
    }
    if (req->recovered) {
        *req->recovered = 0;
    }
    if (req->nonces) {
        *req->nonces = 0;
    }
    if (req->external_required) {
        *req->external_required = false;
    }
    /* Full HAL bring-up. This resets and configures the chip and verifies its ID
     * over the board bus, and arms the per-board IRQ ISR + esp_timers. */
    FuriHalNfcError he = furi_hal_nfc_init();
    if (he != FuriHalNfcErrorNone) {
        ESP_LOGE(TAG, "furi_hal_nfc_init failed: %d", (int)he);
        flipper_nfc_hal_deinit();
        return FLIPPER_MFC_ERROR;
    }

    Nfc *nfc = nfc_alloc();

    /* Wait for a card, and learn its type (each try is one activation attempt).
     * The type seeds the dict-attack data so the extracted block/sector counts
     * are right. */
    MfClassicType type = MfClassicType1k;
    MfClassicError me = MfClassicErrorNotPresent;
    for (int tries = 0; tries < MFC_DETECT_TRIES && !mfc_stopped(req); tries++) {
        me = mf_classic_poller_sync_detect_type(nfc, &type);
        if (me == MfClassicErrorNone) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(MFC_DETECT_DELAY_MS));
    }
    if (me != MfClassicErrorNone) {
        ESP_LOGW(TAG, "detect_type: %d (no card, or not a Classic)", (int)me);
        nfc_free(nfc);
        flipper_nfc_hal_deinit();
        return mfc_stopped(req) ? FLIPPER_MFC_ERROR : FLIPPER_MFC_NOCARD;
    }
    if (mf_classic_get_total_sectors_num(type) > req->sectors) {
        nfc_free(nfc);
        flipper_nfc_hal_deinit();
        return FLIPPER_MFC_UNSUPPORTED;
    }
    ESP_LOGI(TAG, "MIFARE Classic detected: type=%d, %u sectors; %u user keys + embedded dict", (int)type,
        mf_classic_get_total_sectors_num(type), req->nkeys);

    *req->sectors_read = mf_classic_get_total_sectors_num(type);

    /* One poller session runs the whole dictionary attack with the field up. */
    MfcDictAttackCtx ctx = {
        .req = req,
        .data = mf_classic_alloc(),
        .key_pos = 0,
        .dict_cursor = (const char *)mfc_dict_start,
        .dict_count = 0,
        .caller = furi_thread_get_current_id(),
        .error = MfClassicErrorNone,
    };
    if (req->identity) {
        ctx.expected = *req->identity;
    }
    ctx.data->type = type;

    NfcPoller *poller = nfc_poller_alloc(nfc, NfcProtocolMfClassic);
    furi_thread_flags_clear(MFC_DICT_COMPLETE);
    nfc_poller_start(poller, mfc_dict_callback, &ctx);
    bool completed = wait_for_poller(&ctx, req->recover ? 600000 : MFC_ATTACK_MAX_MS);
    furi_thread_flags_clear(MFC_DICT_COMPLETE);
    nfc_poller_stop(poller);
    if (!completed) {
        ctx.error = MfClassicErrorTimeout;
    }

    const MfClassicData *observed = nfc_poller_get_data(poller);
    mf_classic_copy(ctx.data, observed);
    nfc_poller_free(poller);
    if (req->recover) {
        unsigned nonces = flipper_mfc_recovery_nonces();
        if (req->nonces) {
            *req->nonces = nonces > UINT16_MAX ? UINT16_MAX : nonces;
        }
        bool stored = flipper_mfc_recovery_end();
        if (!stored) {
            ctx.error = MfClassicErrorProtocol;
        }
        if (!mfc_stopped(req) && stored && ctx.error != MfClassicErrorProtocol &&
            (ctx.data->key_a_mask || ctx.data->key_b_mask) && !mf_classic_is_card_read(ctx.data)) {
            recover_and_verify(nfc, &ctx);
        }
    }
    if (req->identity) {
        const Iso14443_3aData *iso = ctx.data->iso14443_3a_data;
        memset(req->identity, 0, sizeof *req->identity);
        req->identity->uid_len = iso->uid_len <= sizeof req->identity->uid ? iso->uid_len : 0;
        memcpy(req->identity->uid, iso->uid, req->identity->uid_len);
        memcpy(req->identity->atqa, iso->atqa, 2);
        req->identity->sak = iso->sak;
    }
    uint8_t opened = mfc_extract(ctx.data, req);
    if (req->opened) {
        *req->opened = opened;
    }
    if (req->phase) {
        *req->phase = FLIPPER_MFC_PHASE_DONE;
    }
    if (req->external_required && mf_classic_is_card_read(ctx.data)) {
        *req->external_required = false;
    }

    mf_classic_free(ctx.data);
    nfc_free(nfc);
    flipper_nfc_hal_deinit();

    if (mfc_stopped(req) || (ctx.error != MfClassicErrorNone && !opened) ||
        (req->recover && ctx.error == MfClassicErrorProtocol)) {
        return FLIPPER_MFC_ERROR;
    }
    return FLIPPER_MFC_DONE;
}

static bool mfc_restore_block(
    void *context, uint8_t block, const uint8_t bytes[6], bool key_b, const uint8_t payload[16])
{
    Nfc *nfc = context;
    MfClassicKey key;
    MfClassicBlock data;
    MfClassicBlock check;
    memcpy(key.data, bytes, sizeof key.data);
    memcpy(data.data, payload, sizeof data.data);
    MfClassicKeyType type = key_b ? MfClassicKeyTypeB : MfClassicKeyTypeA;
    return mf_classic_poller_sync_write_block(nfc, block, &key, type, &data) == MfClassicErrorNone &&
           mf_classic_poller_sync_read_block(nfc, block, &key, type, &check) == MfClassicErrorNone &&
           memcmp(data.data, check.data, sizeof data.data) == 0;
}

static bool mfc_write_stopped(const flipper_mfc_write_request_t *req)
{
    return req->stop != NULL && *req->stop;
}

flipper_mfc_write_result_t flipper_mfc_write(const flipper_mfc_write_request_t *req)
{
    FuriHalNfcError he = furi_hal_nfc_init();
    if (he != FuriHalNfcErrorNone) {
        ESP_LOGE(TAG, "write: furi_hal_nfc_init failed: %d", (int)he);
        flipper_nfc_hal_deinit();
        return FLIPPER_MFC_W_ERROR;
    }

    Nfc *nfc = nfc_alloc();

    /* Wait for the target card (and confirm it is a Classic). */
    MfClassicType type = MfClassicType1k;
    MfClassicError me = MfClassicErrorNotPresent;
    for (int tries = 0; tries < MFC_DETECT_TRIES && !mfc_write_stopped(req); tries++) {
        me = mf_classic_poller_sync_detect_type(nfc, &type);
        if (me == MfClassicErrorNone) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(MFC_DETECT_DELAY_MS));
    }
    if (me != MfClassicErrorNone) {
        nfc_free(nfc);
        flipper_nfc_hal_deinit();
        return mfc_write_stopped(req) ? FLIPPER_MFC_W_ERROR : FLIPPER_MFC_W_NOCARD;
    }

    if (mf_classic_get_total_sectors_num(type) != req->sectors) {
        nfc_free(nfc);
        flipper_nfc_hal_deinit();
        return FLIPPER_MFC_W_ERROR;
    }

    flipper_mfc_write_result_t result = flipper_mfc_restore_data(req, mfc_restore_block, nfc);

    nfc_free(nfc);
    flipper_nfc_hal_deinit();

    return result;
}

/* Recheck identity inside the very activation used to authenticate and access
 * each block. The standalone synchronous write API may activate a new card. */
typedef struct {
    Nfc *nfc;
    const flipper_mfc_sync_request_t *req;
    FuriThreadId caller;
    unsigned block;
    MfClassicKey key;
    MfClassicKeyType key_type;
    const uint8_t *desired;
    uint8_t *observed;
    flipper_mfc_sync_block_t result;
} MfcSync;

static NfcCommand mfc_sync_callback(NfcGenericEventEx event, void *context)
{
    MfcSync *s = context;
    const Iso14443_3aPollerEvent *parent = event.parent_event_data;
    MfClassicPoller *poller = event.poller;
    if (parent->type == Iso14443_3aPollerEventTypeReady && (!s->req->stop || !*s->req->stop)) {
        const Iso14443_3aData *tag = iso14443_3a_poller_get_data(poller->iso14443_3a_poller);
        const flipper_mfc_identity_t *expected = &s->req->identity;
        if (tag->uid_len != expected->uid_len || memcmp(tag->uid, expected->uid, tag->uid_len) != 0 ||
            memcmp(tag->atqa, expected->atqa, 2) != 0 || tag->sak != expected->sak) {
            s->result = FLIPPER_MFC_SYNC_WRONG;
        } else if (mf_classic_poller_auth(poller, s->block, &s->key, s->key_type, NULL, false) ==
                   MfClassicErrorNone) {
            MfClassicBlock read;
            MfClassicError error = mf_classic_poller_read_block(poller, s->block, &read);
            if (error == MfClassicErrorNone && s->desired && memcmp(read.data, s->desired, 16) != 0) {
                MfClassicBlock write;
                memcpy(write.data, s->desired, 16);
                if (s->req->stop && *s->req->stop) {
                    error = MfClassicErrorProtocol;
                } else {
                    error = mf_classic_poller_write_block(poller, s->block, &write);
                }
                if (error == MfClassicErrorNone) {
                    error = mf_classic_poller_read_block(poller, s->block, &read);
                }
            }
            if (error == MfClassicErrorNone && (!s->desired || !memcmp(read.data, s->desired, 16))) {
                memcpy(s->observed, read.data, 16);
                s->result = FLIPPER_MFC_SYNC_OK;
            }
            mf_classic_poller_halt(poller);
        }
    }
    furi_thread_flags_set(s->caller, MFC_DICT_COMPLETE);
    return NfcCommandStop;
}

static flipper_mfc_sync_block_t mfc_sync_block(void *context, unsigned block, const uint8_t key[6],
    bool key_b, const uint8_t *desired, uint8_t observed[16])
{
    MfcSync *s = context;
    s->block = block;
    s->key_type = key_b ? MfClassicKeyTypeB : MfClassicKeyTypeA;
    s->desired = desired;
    s->observed = observed;
    s->result = FLIPPER_MFC_SYNC_FAILED;
    memcpy(s->key.data, key, 6);
    NfcPoller *poller = nfc_poller_alloc(s->nfc, NfcProtocolMfClassic);
    furi_thread_flags_clear(MFC_DICT_COMPLETE);
    nfc_poller_start_ex(poller, mfc_sync_callback, s);
    furi_thread_flags_wait(MFC_DICT_COMPLETE, FuriFlagWaitAny, 250);
    nfc_poller_stop(poller);
    nfc_poller_free(poller);
    return s->result;
}

flipper_mfc_write_result_t flipper_mfc_sync(const flipper_mfc_sync_request_t *req)
{
    if (!req || (req->identity.uid_len != 4 && req->identity.uid_len != 7)) {
        return FLIPPER_MFC_W_ERROR;
    }
    if (furi_hal_nfc_init() != FuriHalNfcErrorNone) {
        flipper_nfc_hal_deinit();
        return FLIPPER_MFC_W_ERROR;
    }
    Nfc *nfc = nfc_alloc();
    MfClassicError error = MfClassicErrorNotPresent;
    MfClassicType type = MfClassicType1k;
    for (unsigned i = 0; i < MFC_DETECT_TRIES && (!req->stop || !*req->stop); i++) {
        error = mf_classic_poller_sync_detect_type(nfc, &type);
        if (error == MfClassicErrorNone) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(MFC_DETECT_DELAY_MS));
    }
    flipper_mfc_write_result_t result = FLIPPER_MFC_W_NOCARD;
    if (error == MfClassicErrorNone) {
        if (mf_classic_get_total_block_num(type) != req->blocks) {
            result = FLIPPER_MFC_W_MISMATCH;
        } else {
            MfcSync sync = {.nfc = nfc, .req = req, .caller = furi_thread_get_current_id()};
            result = flipper_mfc_sync_data(req, mfc_sync_block, &sync);
        }
    }
    nfc_free(nfc);
    flipper_nfc_hal_deinit();
    return result;
}
