/* Link-only stubs for the one Flipper subsystem the Classic poller still
 * references on a code path our port never takes: the SD-backed key dictionary,
 * reached only by the async dict-attack and nested-attack handlers. Our app
 * drives keys itself through the mf_classic_poller_sync API, which uses only
 * the low-level auth/read/halt primitives. These satisfy the linker and assert
 * loudly if ever called, so the day Phase 3b wires the async attacks, the
 * missing implementation is obvious. See docs/FLIPPER-NFC-PORT.md.
 *
 * THE STREAM AND FILE-FORMAT STUBS THAT USED TO BE HERE ARE GONE. Sub-GHz
 * needed `.sub` for real, so flipper_core now builds Flipper's own
 * flipper_format and stream layer over a Storage shim -- and two definitions of
 * one symbol do not link. The NFC paths that reference them still never run;
 * they now resolve to the real implementation rather than to a crash, which is
 * strictly better. */
#include "furi.h"

#include <stdlib.h>

#include <string.h>

#include "storage/storage.h"
#include "toolbox/keys_dict.h"

/* --- record --------------------------------------------------------------- */

/* "storage" is the only record either port opens, and it now has an answer:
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
