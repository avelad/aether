#include "flipper_mfc_restore.h"
#include "nfc_memory.h"

flipper_mfc_write_result_t flipper_mfc_restore_data(const flipper_mfc_write_request_t *req,
    flipper_mfc_restore_block_fn restore, void *context)
{
    if (!req || !req->dump || !nfc_classic_blocks(req->sectors) || !restore) return FLIPPER_MFC_W_ERROR;
    unsigned verified = 0;
    if (req->pct) *req->pct = 0;
    unsigned blocks = nfc_classic_blocks(req->sectors);
    unsigned total = blocks - req->sectors - 1;
    for (unsigned block = 1; block < blocks; block++) {
        if (req->stop && *req->stop) return FLIPPER_MFC_W_ERROR;
        unsigned sector = nfc_classic_sector(block);
        unsigned trailer_block = nfc_classic_first(sector) + nfc_classic_sector_blocks(sector) - 1;
        if (block == trailer_block || !nfc_classic_valid(req->valid_blocks, block)) continue;
        const uint8_t *trailer = req->dump + trailer_block * 16;
        bool ok = false;
        if (req->key_a_mask & (UINT64_C(1) << sector))
            ok = restore(context, block, trailer, false, req->dump + block * 16);
        if (!ok && (req->key_b_mask & (UINT64_C(1) << sector)))
            ok = restore(context, block, trailer + 10, true, req->dump + block * 16);
        if (ok) verified++;
        if (req->pct) *req->pct = (int)(verified * 100 / total);
    }
    if (verified == total) return FLIPPER_MFC_W_DONE;
    return verified ? FLIPPER_MFC_W_PARTIAL : FLIPPER_MFC_W_ERROR;
}
