#include "flipper_mfc_restore.h"

flipper_mfc_write_result_t flipper_mfc_restore_data(const flipper_mfc_write_request_t *req,
    flipper_mfc_restore_block_fn restore, void *context)
{
    if (!req || !req->dump || req->sectors != 16 || !restore) return FLIPPER_MFC_W_ERROR;
    unsigned verified = 0;
    if (req->pct) *req->pct = 0;
    /* Classic 1K: 16 sectors of four blocks, excluding 16 trailers and block 0.
     * 47 is the complete data area, including unread/unwritable blocks. */
    for (uint8_t block = 1; block < 64; block++) {
        if (req->stop && *req->stop) return FLIPPER_MFC_W_ERROR;
        if (block % 4 == 3 || !(req->valid_blocks & (UINT64_C(1) << block))) continue;
        unsigned sector = block / 4;
        const uint8_t *trailer = req->dump + (sector * 4 + 3) * 16;
        bool ok = false;
        if (req->key_a_mask & (1u << sector))
            ok = restore(context, block, trailer, false, req->dump + block * 16);
        if (!ok && (req->key_b_mask & (1u << sector)))
            ok = restore(context, block, trailer + 10, true, req->dump + block * 16);
        if (ok) verified++;
        if (req->pct) *req->pct = (int)(verified * 100 / 47);
    }
    if (verified == 47) return FLIPPER_MFC_W_DONE;
    return verified ? FLIPPER_MFC_W_PARTIAL : FLIPPER_MFC_W_ERROR;
}
