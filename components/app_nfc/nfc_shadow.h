/* Flipper's .shd sidecar contains a native Classic image. The .nfc is the baseline. */
#pragma once
#include "nfc_file.h"

#define NFC_CLASSIC_IMAGE_MAX (NFC_CLASSIC_MAX_BLOCKS*16u)
bool nfc_shadow_exists(const char *original);
bool nfc_shadow_discard(const char *original);
bool nfc_shadow_load(const char *original,const board_nfc_tag_t *tag,
                     const uint8_t *baseline,size_t length,uint8_t *output);
bool nfc_shadow_save(const char *original,const board_nfc_tag_t *tag,const uint8_t *dump,size_t length);
