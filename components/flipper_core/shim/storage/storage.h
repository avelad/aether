/* Flipper's Storage service, reduced to what the file format actually calls.
 *
 * Upstream this is a whole service behind a message queue, with records, a
 * virtual filesystem and two mount points. Everything the vendored
 * `lib/toolbox/stream` and `lib/flipper_format` reach for, though, is the file
 * half of it -- open, read, write, seek, tell, truncate, size, eof -- which is
 * stdio with different spelling. So that is what this is: fourteen functions
 * over <stdio.h>, on the FAT volume the board already mounts.
 *
 * `Storage*` is a handle upstream code carries around and never inspects. Here
 * it is a single static instance handed out by furi_record_open("storage"); it
 * exists so the vendored signatures stay verbatim, not because it holds state.
 *
 * The one real difference from upstream is the path namespace: Flipper writes
 * `/ext/...`, this board mounts `/sdcard`. Nothing in the format stores a path,
 * so the translation belongs at the call site, not here. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "furi_string.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Flipper's external-storage mount point. file_stream.c builds a scratch path
 * with it while truncating, so it has to exist and has to be writable on THIS
 * board -- where the SD card is at /sdcard, not /ext. */
#define STORAGE_EXT_PATH_PREFIX "/sdcard"
#define EXT_PATH(path)          STORAGE_EXT_PATH_PREFIX "/" path

typedef struct Storage Storage;

/* The name furi_record_open() answers to; NFC's vendored poller uses it. */
#define RECORD_STORAGE "storage"

/* The single instance furi_record_open("storage") hands out. */
Storage* flipper_storage_record(void);
typedef struct File File;

typedef enum {
    FSAM_READ = (1 << 0),
    FSAM_WRITE = (1 << 1),
    FSAM_READ_WRITE = FSAM_READ | FSAM_WRITE,
} FS_AccessMode;

typedef enum {
    FSOM_OPEN_EXISTING = 1,
    FSOM_OPEN_ALWAYS = 2,
    FSOM_OPEN_APPEND = 4,
    FSOM_CREATE_NEW = 8,
    FSOM_CREATE_ALWAYS = 16,
} FS_OpenMode;

typedef enum {
    FSE_OK,
    FSE_NOT_READY,
    FSE_EXIST,
    FSE_NOT_EXIST,
    FSE_INVALID_PARAMETER,
    FSE_DENIED,
    FSE_INVALID_NAME,
    FSE_INTERNAL,
    FSE_NOT_IMPLEMENTED,
    FSE_ALREADY_OPEN,
} FS_Error;

File* storage_file_alloc(Storage* storage);
void storage_file_free(File* file);
bool storage_file_open(
    File* file,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode);
bool storage_file_close(File* file);
bool storage_file_is_open(File* file);
size_t storage_file_read(File* file, void* buff, size_t bytes_to_read);
size_t storage_file_write(File* file, const void* buff, size_t bytes_to_write);
bool storage_file_seek(File* file, uint32_t offset, bool from_start);
uint64_t storage_file_tell(File* file);
bool storage_file_truncate(File* file);
uint64_t storage_file_size(File* file);
bool storage_file_sync(File* file);
bool storage_file_eof(File* file);
FS_Error storage_file_get_error(File* file);
FS_Error storage_common_remove(Storage* storage, const char* path);
void storage_get_next_filename(
    Storage* storage,
    const char* dirname,
    const char* filename,
    const char* fileextension,
    FuriString* nextfilename,
    uint8_t max_len);

#ifdef __cplusplus
}
#endif
