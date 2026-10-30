/* Storage-backed keys_dict is required by enhanced/nested attacks, which are
 * not enabled. The async Standard poller requests keys from Aether's callback.
 * These unused hooks return no dictionary; flipper_core supplies the actual
 * Storage, stream and flipper_format implementations. See docs/apps/NFC.md. */
#include "furi.h"

#include <stdlib.h>

#include <string.h>

#include "storage/storage.h"
#include "toolbox/keys_dict.h"

/* --- record --------------------------------------------------------------- */

/* "storage" is the only record either port opens, and it has an answer:
 * flipper_core's Storage shim over stdio. */
void* furi_record_open(const char* name) {
    if(name && strcmp(name, "storage") == 0) return flipper_storage_record();
    furi_crash_impl("furi_record_open: unknown record");
    return NULL;
}

void furi_record_close(const char* name) {
    UNUSED(name);
}

/* --- keys_dict ------------------------------------------------------------ */

bool keys_dict_check_presence(const char* path) {
    UNUSED(path);
    return false;
}

KeysDict* keys_dict_alloc(const char* path, KeysDictMode mode, size_t key_size) {
    UNUSED(path);
    UNUSED(mode);
    UNUSED(key_size);
    return NULL;
}

void keys_dict_free(KeysDict* instance) {
    UNUSED(instance);
}

void keys_dict_rewind(KeysDict* instance) {
    UNUSED(instance);
}

bool keys_dict_get_next_key(KeysDict* instance, uint8_t* key, size_t key_size) {
    UNUSED(instance);
    UNUSED(key);
    UNUSED(key_size);
    return false;
}

size_t keys_dict_get_total_keys(KeysDict* instance) {
    UNUSED(instance);
    return 0;
}
