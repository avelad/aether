/* Chip-independent Classic 1K restoration policy. */
#pragma once
#include "flipper_nfc_mfc.h"
/* Write and read back one block with an explicitly known key. */
typedef bool (*flipper_mfc_restore_block_fn)(
    void *context, uint8_t block, const uint8_t key[6], bool key_b, const uint8_t data[16]);
flipper_mfc_write_result_t flipper_mfc_restore_data(
    const flipper_mfc_write_request_t *req, flipper_mfc_restore_block_fn restore, void *context);

/* Access in the pinned activation. A NULL desired value requests a read. */
typedef enum {
    FLIPPER_MFC_SYNC_OK,
    FLIPPER_MFC_SYNC_FAILED,
    FLIPPER_MFC_SYNC_WRONG
} flipper_mfc_sync_block_t;
typedef flipper_mfc_sync_block_t (*flipper_mfc_sync_block_fn)(void *context, unsigned block,
    const uint8_t key[6], bool key_b, const uint8_t *desired, uint8_t observed[16]);
flipper_mfc_write_result_t flipper_mfc_sync_data(
    const flipper_mfc_sync_request_t *req, flipper_mfc_sync_block_fn access, void *context);
