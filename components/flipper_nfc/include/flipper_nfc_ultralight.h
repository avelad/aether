#pragma once
#include "board.h"
#ifdef __cplusplus
extern "C" {
#endif
/* A supplied key is tried once: four-byte PWD or sixteen-byte Ultralight C
 * 3DES key. Public/manual reads never start a dictionary search. */
bool flipper_ultralight_run(const board_nfc_tag_t *expected, const uint8_t *key, size_t key_size,
    const volatile bool *stop, volatile unsigned *percent, board_nfc_tag_t *tag, uint8_t *dump,
    size_t capacity, size_t *size);
/* Explicit Ultralight C search: user dictionary, then Flipper's embedded asset.
 * One mutual-authentication attempt per activation, pinned to the same UID. */
bool flipper_ultralight_dictionary_run(const board_nfc_tag_t *expected, const char *user_dictionary,
    const volatile bool *stop, volatile unsigned *percent, volatile board_nfc_ultralight_progress_t *progress,
    board_nfc_tag_t *tag, uint8_t *dump, size_t capacity, size_t *size);
board_nfc_wr_state_t flipper_ultralight_restore(const board_nfc_tag_t *source, const uint8_t *dump,
    size_t size, const uint8_t *key, size_t key_size, const volatile bool *stop, volatile unsigned *percent);
#ifdef __cplusplus
}
#endif
