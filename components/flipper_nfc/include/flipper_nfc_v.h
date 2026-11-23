/* ISO15693/ICODE model seam, shared by firmware, simulator and host tests. */
#pragma once
#include "board.h"
#ifdef __cplusplus
extern "C" {
#endif
bool flipper_nfc_v_identify(board_nfc_tag_t *tag);
const char *flipper_nfc_v_name(const board_nfc_tag_t *tag);
bool flipper_nfc_v_password_supported(const board_nfc_tag_t *tag, unsigned type);
bool flipper_nfc_v_emulatable(const board_nfc_tag_t *tag, size_t length);
/* NXP transmits password MSB first, XORed with alternating random LSB/MSB. */
void flipper_nfc_v_password(uint32_t password, const uint8_t random[2], uint8_t wire[4]);
#ifdef __cplusplus
}
#endif
