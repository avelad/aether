/* Flipper-backed MIFARE Classic read for the board layer. See
 * docs/apps/NFC.md (layer 4).
 *
 * This is the seam between board_nfc (which owns the chip lifecycle, the app's
 * .nfc store and the key dictionary) and Flipper's proven transport + Crypto1.
 * The caller supplies the dictionary and output buffers; this runs Flipper's
 * async Standard dictionary attack (one field session, its own key-reuse) and
 * answers the poller's key requests from that dictionary.
 *
 * It brings up furi_hal_nfc, runs the attack, and tears it back down, so a call
 * is self-contained: on return the Flipper HAL is deinitialised. RFAL keeps its
 * live SPI device throughout -- board_nfc restores RFAL's chip config + ISR
 * afterwards (see mfc_task). */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t uid[10], uid_len, atqa[2], sak;
} flipper_mfc_identity_t;
enum {
    FLIPPER_MFC_PHASE_DICTIONARY,
    FLIPPER_MFC_PHASE_COLLECT,
    FLIPPER_MFC_PHASE_COMPUTE,
    FLIPPER_MFC_PHASE_VERIFY,
    FLIPPER_MFC_PHASE_DONE
};

typedef struct {
    bool recover;
    volatile uint8_t *phase;
    volatile uint16_t *nonces, *recovered;
    volatile bool *external_required;
    flipper_mfc_identity_t *identity; /* identity of the card actually read */
    const uint8_t *keys; /* dictionary: nkeys * 6 bytes, MSB-first per key */
    uint16_t nkeys;
    uint8_t sectors; /* output capacity, up to 40 sectors */
    volatile uint8_t *sectors_read; /* detected geometry */

    /* Outputs, sized by the caller for `sectors`. */
    uint8_t *dump; /* capacity for 4096 physical bytes; only read blocks are written */
    uint8_t (*key_a)[6]; /* [sectors][6]: the working key A per sector */
    uint8_t (*key_b)[6]; /* [sectors][6]: the working key B per sector */
    uint64_t *found_a; /* bitmask: sectors whose key A was found */
    uint64_t *valid_blocks; /* 4 words, 1 bit per block actually read */
    uint64_t *found_b; /* bitmask: sectors whose key B was found */

    /* Live progress; each may be NULL. `stop` is polled to abort. */
    volatile uint8_t *cur_sector;
    volatile uint16_t *key_index;
    volatile uint8_t *opened;
    volatile bool *stop;
} flipper_mfc_request_t;

typedef enum {
    FLIPPER_MFC_DONE = 0, /* the sweep finished (some sectors may be closed) */
    FLIPPER_MFC_NOCARD, /* no card, or not a MIFARE Classic */
    FLIPPER_MFC_UNSUPPORTED, /* geometry larger than the caller capacity */
    FLIPPER_MFC_ERROR, /* HAL bring-up failed, or the caller aborted */
} flipper_mfc_result_t;

flipper_mfc_result_t flipper_mfc_read(const flipper_mfc_request_t *req);

/* --- MIFARE Classic write (restore data blocks) --------------------------- */

typedef struct {
    const uint8_t *dump; /* physical memory bytes; the keys live in each sector's
                          * trailer (bytes 0..5 key A, 10..15 key B) as the read
                          * left them, and are used to authenticate. */
    uint8_t sectors; /* 5 (Mini), 16 (1K), or 40 (4K) */
    uint64_t valid_blocks[4];
    uint64_t key_a_mask, key_b_mask;

    volatile int *pct; /* 0..100 progress (may be NULL) */
    volatile bool *stop; /* polled to abort */
} flipper_mfc_write_request_t;

typedef enum {
    FLIPPER_MFC_W_DONE = 0, /* the writable data blocks were written */
    FLIPPER_MFC_W_PARTIAL, /* some requested data failed verification */
    FLIPPER_MFC_W_NOCARD, /* no card, or not a MIFARE Classic */
    FLIPPER_MFC_W_MISMATCH, /* activated card does not match the original */
    FLIPPER_MFC_W_ERROR, /* HAL bring-up failed, aborted, or nothing wrote */
} flipper_mfc_write_result_t;

/* Restore the dump's DATA blocks to a card, authenticating with the dump's own
 * keys. Sector trailers (keys/access) and the manufacturer block 0 are left
 * untouched -- this cannot brick a sector. The chip handoff is the caller's job
 * (board_nfc), same as the read. */
flipper_mfc_write_result_t flipper_mfc_write(const flipper_mfc_write_request_t *req);

typedef struct {
    flipper_mfc_identity_t identity;
    unsigned blocks;
    const uint8_t *original, *modified;
    uint8_t *capture; /* Full output image for update, NULL for write. */
    volatile int *pct;
    volatile bool *stop;
} flipper_mfc_sync_request_t;

flipper_mfc_write_result_t flipper_mfc_sync(const flipper_mfc_sync_request_t *req);

#ifdef __cplusplus
}
#endif
