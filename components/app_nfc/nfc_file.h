/* Native Flipper NFC files. Payload bytes retain their physical memory offsets. */
#pragma once
#include "board.h"
#define NFC_DUMP_MAX (64u * 1024u)
bool nfc_card_writable(const board_nfc_tag_t *tag, size_t len);
bool nfc_card_memory_emulatable(const board_nfc_tag_t *tag, size_t len);
bool nfc_file_load(const char *path, board_nfc_tag_t *tag, uint8_t *dump,
                   size_t cap, size_t *len);
bool nfc_file_save(const char *path, const board_nfc_tag_t *tag,
                   const uint8_t *dump, size_t len);
/* Keep an existing capture of the same identity and protocol, or reserve a
 * distinct filename when the UID is shared by another card personality. */
bool nfc_file_capture_name(const char *directory,const board_nfc_tag_t *tag,char *name,size_t capacity);
