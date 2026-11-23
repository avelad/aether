/* Read-only NFC Forum NDEF presentation. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "board.h"

typedef enum {
    NFC_NDEF_TEXT,
    NFC_NDEF_URI,
    NFC_NDEF_CONTACT,
    NFC_NDEF_WIFI,
    NFC_NDEF_BLUETOOTH,
    NFC_NDEF_ANDROID,
    NFC_NDEF_CALENDAR,
    NFC_NDEF_TARGET,
    NFC_NDEF_HANDOVER,
} nfc_ndef_kind_t;
typedef void (*nfc_ndef_record_cb)(nfc_ndef_kind_t kind, const char *value, void *context);
bool nfc_ndef_each(const uint8_t *message, size_t length, nfc_ndef_record_cb visit, void *context);
void nfc_ndef_memory(
    const board_nfc_tag_t *tag, const uint8_t *data, size_t length, nfc_ndef_record_cb visit, void *context);
