/* Chip-independent Classic 1K restoration policy. */
#pragma once
#include "flipper_nfc_mfc.h"
/* Write and read back one block with an explicitly known key. */
typedef bool (*flipper_mfc_restore_block_fn)(void *context, uint8_t block,
    const uint8_t key[6], bool key_b, const uint8_t data[16]);
flipper_mfc_write_result_t flipper_mfc_restore_data(const flipper_mfc_write_request_t *req,
    flipper_mfc_restore_block_fn restore, void *context);
