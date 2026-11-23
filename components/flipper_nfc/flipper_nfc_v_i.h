#pragma once
#include "flipper_nfc_v.h"
#include <nfc/protocols/slix/slix.h>
void flipper_nfc_v_to_iso(
    Iso15693_3Data *data, const board_nfc_tag_t *tag, const uint8_t *raw, size_t length);
void flipper_nfc_v_to_slix(SlixData *data, const board_nfc_tag_t *tag);
void flipper_nfc_v_from_slix(board_nfc_tag_t *tag, const SlixData *data);
