/* Read-only NFC Forum NDEF presentation. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "board.h"

typedef void (*nfc_ndef_record_cb)(bool uri, const char *value, void *context);
bool nfc_ndef_each(const uint8_t *message, size_t length, nfc_ndef_record_cb visit, void *context);
void nfc_ndef_memory(const board_nfc_tag_t *tag, const uint8_t *data, size_t length,
                     nfc_ndef_record_cb visit, void *context);
