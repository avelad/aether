/* Streaming six-byte Classic and sixteen-byte Ultralight C dictionaries. */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct KeysDict KeysDict;

typedef enum {
    KeysDictModeOpenExisting,
    KeysDictModeOpenAlways,
} KeysDictMode;

bool keys_dict_check_presence(const char* path);
KeysDict* keys_dict_alloc(const char* path, KeysDictMode mode, size_t key_size);
void keys_dict_free(KeysDict* instance);
void keys_dict_rewind(KeysDict* instance);
bool keys_dict_get_next_key(KeysDict* instance, uint8_t* key, size_t key_size);
size_t keys_dict_get_total_keys(KeysDict* instance);
bool keys_dict_error(const KeysDict* instance);

#ifdef __cplusplus
}
#endif
