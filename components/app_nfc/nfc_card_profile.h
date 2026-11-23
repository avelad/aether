/* Read-only summaries for supported non-transit NFC formats. */
#pragma once
#include "board.h"

typedef enum {
    NFC_CARD_ACCESS_CODE,
    NFC_CARD_CHECKSUM,
    NFC_CARD_NUMBER,
    NFC_CARD_VALUE,
    NFC_CARD_FIGURE,
    NFC_CARD_FACILITY,
    NFC_CARD_ISSUE,
    NFC_CARD_BITS,
    NFC_CARD_BALANCE,
    NFC_CARD_PREVIOUS_BALANCE,
    NFC_CARD_ROOM,
    NFC_CARD_START,
    NFC_CARD_END,
    NFC_CARD_RIDES,
    NFC_CARD_PRODUCTION,
    NFC_CARD_OPERATIONS,
    NFC_CARD_HISTORY,
    NFC_CARD_TYPE,
} nfc_card_field_t;

typedef struct {
    const char *name;
    unsigned count;
    struct {
        nfc_card_field_t field;
        char value[64];
    } rows[12];
} nfc_card_profile_t;

void nfc_card_profile(const board_nfc_tag_t *tag, const uint8_t *data, size_t size, nfc_card_profile_t *out);
