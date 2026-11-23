#include "flipper_mfc_restore.h"
#include "nfc_memory.h"

flipper_mfc_write_result_t flipper_mfc_restore_data(
    const flipper_mfc_write_request_t *req, flipper_mfc_restore_block_fn restore, void *context)
{
    if (!req || !req->dump || !nfc_classic_blocks(req->sectors) || !restore) {
        return FLIPPER_MFC_W_ERROR;
    }
    unsigned verified = 0;
    if (req->pct) {
        *req->pct = 0;
    }
    unsigned blocks = nfc_classic_blocks(req->sectors);
    unsigned total = blocks - req->sectors - 1;
    for (unsigned block = 1; block < blocks; block++) {
        if (req->stop && *req->stop) {
            return FLIPPER_MFC_W_ERROR;
        }
        unsigned sector = nfc_classic_sector(block);
        unsigned trailer_block = nfc_classic_first(sector) + nfc_classic_sector_blocks(sector) - 1;
        if (block == trailer_block || !nfc_classic_valid(req->valid_blocks, block)) {
            continue;
        }
        const uint8_t *trailer = req->dump + trailer_block * 16;
        bool ok = false;
        if (req->key_a_mask & (UINT64_C(1) << sector)) {
            ok = restore(context, block, trailer, false, req->dump + block * 16);
        }
        if (!ok && (req->key_b_mask & (UINT64_C(1) << sector))) {
            ok = restore(context, block, trailer + 10, true, req->dump + block * 16);
        }
        if (ok) {
            verified++;
        }
        if (req->pct) {
            *req->pct = (int)(verified * 100 / total);
        }
    }
    if (verified == total) {
        return FLIPPER_MFC_W_DONE;
    }
    return verified ? FLIPPER_MFC_W_PARTIAL : FLIPPER_MFC_W_ERROR;
}

static flipper_mfc_sync_block_t sync_access(const flipper_mfc_sync_request_t *req,
    flipper_mfc_sync_block_fn access, void *context, unsigned block, const uint8_t *desired,
    uint8_t observed[16])
{
    if (req->stop && *req->stop) {
        return FLIPPER_MFC_SYNC_FAILED;
    }
    unsigned sector = nfc_classic_sector(block);
    const uint8_t *trailer =
        req->original + 16u * (nfc_classic_first(sector) + nfc_classic_sector_blocks(sector) - 1);
    flipper_mfc_sync_block_t result = access(context, block, trailer, false, desired, observed);
    if (result == FLIPPER_MFC_SYNC_FAILED && (!req->stop || !*req->stop)) {
        result = access(context, block, trailer + 10, true, desired, observed);
    }
    return result;
}

flipper_mfc_write_result_t flipper_mfc_sync_data(
    const flipper_mfc_sync_request_t *req, flipper_mfc_sync_block_fn access, void *context)
{
    if (!req || !access || !req->original || !nfc_classic_sectors(req->blocks) ||
        !!req->modified == !!req->capture) {
        return FLIPPER_MFC_W_ERROR;
    }
    unsigned total = 0;
    for (unsigned i = 0; i < req->blocks; i++) {
        bool changed = req->modified && memcmp(req->original + i * 16u, req->modified + i * 16u, 16) != 0;
        if (!nfc_classic_data_block(i)) {
            if (changed) {
                return FLIPPER_MFC_W_ERROR;
            }
        } else if (!req->modified || changed) {
            total++;
        }
    }
    if (req->pct) {
        *req->pct = 0;
    }
    uint8_t observed[16];
    flipper_mfc_sync_block_t result = sync_access(req, access, context, 0, NULL, observed);
    if (result == FLIPPER_MFC_SYNC_WRONG ||
        (result == FLIPPER_MFC_SYNC_OK && memcmp(observed, req->original, 16) != 0)) {
        return FLIPPER_MFC_W_MISMATCH;
    }
    if (result != FLIPPER_MFC_SYNC_OK) {
        return FLIPPER_MFC_W_ERROR;
    }
    if (req->capture) {
        memcpy(req->capture, req->original, req->blocks * 16u);
    }

    unsigned verified = 0;
    for (unsigned i = 1; i < req->blocks; i++) {
        if (!nfc_classic_data_block(i)) {
            continue;
        }
        const uint8_t *desired = req->modified ? req->modified + i * 16u : NULL;
        if (desired && !memcmp(req->original + i * 16u, desired, 16)) {
            continue;
        }
        result = sync_access(req, access, context, i, desired, observed);
        if (result != FLIPPER_MFC_SYNC_OK || (desired && memcmp(observed, desired, 16) != 0)) {
            if (desired && verified) {
                return FLIPPER_MFC_W_PARTIAL;
            }
            return result == FLIPPER_MFC_SYNC_WRONG ? FLIPPER_MFC_W_MISMATCH : FLIPPER_MFC_W_ERROR;
        }
        if (req->capture) {
            memcpy(req->capture + i * 16u, observed, 16);
        }
        verified++;
        if (req->pct) {
            *req->pct = (int)(verified * 100 / total);
        }
    }
    if (req->pct) {
        *req->pct = 100;
    }
    return FLIPPER_MFC_W_DONE;
}
