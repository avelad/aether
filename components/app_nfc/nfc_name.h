#pragma once
#include <stdbool.h>
#include <stddef.h>
/* UTF-8 display names are separate from the stable ANFC file identity. */
#define NFC_NAME_CAP 129
bool nfc_name_load(const char *card_path, char *name, size_t cap);
bool nfc_name_save(const char *card_path, const char *name);
bool nfc_name_remove(const char *card_path);
