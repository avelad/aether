#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    NFC_DICTIONARY_CLASSIC = 6,
    NFC_DICTIONARY_ULTRALIGHT_C = 16,
} nfc_dictionary_t;

typedef enum {
    NFC_DICTIONARY_OK,
    NFC_DICTIONARY_DUPLICATE,
    NFC_DICTIONARY_LIMIT,
    NFC_DICTIONARY_IO,
} nfc_dictionary_result_t;

#define NFC_DICTIONARY_CLASSIC_LIMIT 512
#define NFC_DICTIONARY_ULTRALIGHT_USER_FILE "mf_ultralight_c_dict_user.nfc"

/* Each entry is exactly kind bytes. A zero limit requests all entries.
 * Pass NULL for keys to request just the count. The caller frees a snapshot. */
bool flipper_nfc_dictionary_snapshot(nfc_dictionary_t kind, bool system,
                                     size_t limit, uint8_t **keys, size_t *count);
size_t flipper_nfc_dictionary_classic_keys(uint8_t *keys, size_t capacity);
bool flipper_nfc_dictionary_parse(nfc_dictionary_t kind, const char *text, uint8_t *key);
nfc_dictionary_result_t flipper_nfc_dictionary_update(nfc_dictionary_t kind, const uint8_t *key,
                                                      bool add);
bool flipper_nfc_dictionary_store_recovered(const uint8_t key[NFC_DICTIONARY_CLASSIC]);
const uint8_t *flipper_nfc_dictionary_profile_key(bool classic_4k, unsigned index);
