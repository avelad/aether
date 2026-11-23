/* UID-derived passwords and the read-only Type 2 target used to capture PWD_AUTH. */
#pragma once
#include "board.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    NFC_UL_AMIIBO,
    NFC_UL_XIAOMI
} nfc_ul_profile_t;

bool flipper_ul_pwd_model(const board_nfc_tag_t *tag, uint8_t *type);
bool flipper_ul_derive_password(const board_nfc_tag_t *tag, nfc_ul_profile_t profile, uint8_t pwd[4]);
bool flipper_ul_capture_ready(const board_nfc_tag_t *tag, const uint8_t *dump, size_t size);

typedef enum {
    NFC_UL_CAPTURE_NAK,
    NFC_UL_CAPTURE_REPLY,
    NFC_UL_CAPTURE_PASSWORD
} nfc_ul_capture_action_t;
/* Input is a byte-aligned frame with CRC-A already validated and removed.
 * Replies use the supplied capacity and are unframed. A password is four bytes. */
nfc_ul_capture_action_t flipper_ul_capture_command(const board_nfc_tag_t *tag, const uint8_t *dump,
    size_t size, const uint8_t *frame, size_t length, uint8_t *reply, size_t capacity, size_t *reply_size);

#ifdef __cplusplus
}
#endif
