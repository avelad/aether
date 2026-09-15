/* <toolbox/keys_dict.h>: minimal shim. The Classic poller's built-in dict-attack
 * and nested paths iterate keys from an SD-backed dictionary; our app drives keys
 * itself through the sync API, so these exist to compile and link, not to run. A
 * real implementation lands when the async dict-attack is wired (Phase 3b). */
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

#ifdef __cplusplus
}
#endif
