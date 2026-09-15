/* <storage/storage.h>: minimal shim. The only NFC code path that touches the
 * Flipper storage record is the nested-attack nonce log (Phase 3b, never taken
 * in the dictionary read path), so these declarations exist to compile and link,
 * not to run. A real SD-backed implementation lands with Phase 3b. */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#define RECORD_STORAGE "storage"

/* External-storage (SD) path prefix. Must expand without parentheses so adjacent
 * string-literal concatenation keeps working: EXT_PATH("nfc") "/" "x". */
#define EXT_PATH(path) "/ext/" path

typedef struct Storage Storage;

typedef enum {
    FSAM_READ = (1 << 0),
    FSAM_WRITE = (1 << 1),
} FS_AccessMode;

typedef enum {
    FSOM_OPEN_EXISTING = 1,
    FSOM_OPEN_ALWAYS = 2,
    FSOM_OPEN_APPEND = 4,
    FSOM_CREATE_NEW = 8,
    FSOM_CREATE_ALWAYS = 16,
} FS_OpenMode;

#ifdef __cplusplus
}
#endif
