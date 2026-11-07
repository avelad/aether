/* Flipper-backed NFC-A card emulation for the board layer. See
 * docs/apps/NFC.md (layer 4, listener).
 *
 * Companion to flipper_nfc_mfc.h (read/write). This runs Flipper's ported
 * listener stack so the device answers a reader as a card:
 *
 *   - UID mode        the ISO14443-3A listener alone. The ST25R3916 answers
 *                     anticollision (ATQA/SAK/UID) in hardware; nothing else is
 *                     served. Enough for access control that only checks the UID
 *                     (any NFC-A card -- including a MIFARE Classic, whose data
 *                     cannot be emulated without Crypto1 custom parity).
 *   - Ultralight mode the MIFARE Ultralight / NTAG listener on top, which serves
 *                     READ / FAST_READ / GET_VERSION / ... from the saved pages,
 *                     so a phone reads the stored memory back.
 *
 * Like the read/write, a call is self-contained: it brings up furi_hal_nfc
 * (taking the board's IRQ ISR), runs the listener on Flipper's worker thread until
 * `stop`, then tears the HAL down. RFAL keeps its live bus device throughout;
 * board_nfc restores RFAL's chip config + ISR afterwards (see the emu task).
 *
 * Classic Mini/1K/4K adds the Classic listener when the physical dump and both
 * keys of every sector are known. Encrypted parity TX uses RMT on the configured
 * SPI MOSI route; the AIR transport has no configured transparent TX route.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "board.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    FLIPPER_EMU_MODE_UID = 0, /* answer anticollision only (UID/ATQA/SAK) */
    FLIPPER_EMU_MODE_CLASSIC, /* Mini/1K/4K from complete data and known keys */
    FLIPPER_EMU_MODE_ULTRALIGHT, /* complete identified Ultralight/NTAG memory from `dump` */
    FLIPPER_EMU_MODE_ISO15693,
    FLIPPER_EMU_MODE_FELICA,
    FLIPPER_EMU_MODE_DESFIRE,
    FLIPPER_EMU_MODE_NDEF,
} flipper_emu_mode_t;

typedef struct {
    flipper_emu_mode_t mode;

    uint8_t uid[10];
    uint8_t uid_len; /* 4, 7 or 10 */
    uint8_t atqa[2]; /* [0] = low byte on air, [1] = high byte */
    uint8_t sak;

    /* Ultralight only: the saved user memory, 4 bytes per page. */
    const uint8_t* dump;
    size_t dump_len;
    uint16_t blocks;
    uint64_t valid_blocks[4];
    uint64_t key_a_mask, key_b_mask;
    uint8_t ultralight_type;
    bool ultralight_identified;
    const board_nfc_tag_t *tag;
    const nfc_desfire_key_t *desfire_keys;
    size_t desfire_key_count;
    uint8_t version[8]; /* exact supported GET_VERSION response */
    uint8_t signature[32], tearing[3];
    uint32_t counters[3], auth_attempts;

    /* Live state, polled by the caller; each may be NULL. */
    volatile uint8_t* active; /* 1 while a reader is engaging, 0 when idle */
    volatile bool* stop; /* polled to end the emulation */
    uint8_t *classic_snapshot; /* Optional in-place snapshot, after the listener stops. */
    bool *classic_changed;
    uint8_t* captured_pwd; /* Optional four-byte output from the Type 2 capture session. */
} flipper_emu_request_t;

typedef enum {
    FLIPPER_EMU_DONE = 0, /* the emulation ran and stopped cleanly */
    FLIPPER_EMU_ERROR, /* HAL bring-up or listener start failed */
} flipper_emu_result_t;

/* Emulate a card until *req->stop. Blocks the calling task for the whole
 * session (the listener itself runs on Flipper's worker thread). */
flipper_emu_result_t flipper_emu_run(const flipper_emu_request_t* req);

#ifdef __cplusplus
}
#endif
