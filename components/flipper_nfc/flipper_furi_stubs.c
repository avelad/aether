/* Link-only stubs for the Flipper subsystems the Classic poller references on
 * code paths our port never takes: the storage record, file streams, and the
 * SD-backed key dictionary. All of these are reached only by the async
 * dict-attack and nested-attack handlers; our app drives keys itself through the
 * mf_classic_poller_sync API, which uses only the low-level auth/read/halt
 * primitives. These satisfy the linker and assert loudly if ever called, so the
 * day Phase 3b wires the async attacks, the missing implementation is obvious.
 * See docs/FLIPPER-NFC-PORT.md. */
#include "furi.h"

#include <stdlib.h>

#include "stream/stream.h"
#include "stream/buffered_file_stream.h"
#include "storage/storage.h"
#include "toolbox/keys_dict.h"
#include "flipper_format.h"

/* --- record --------------------------------------------------------------- */

void* furi_record_open(const char* name) {
    UNUSED(name);
    furi_crash_impl("furi_record_open: storage not ported (Phase 3b)");
    return NULL;
}

void furi_record_close(const char* name) {
    UNUSED(name);
}

/* --- stream --------------------------------------------------------------- */

void stream_free(Stream* stream) {
    UNUSED(stream);
}

bool stream_write_string(Stream* stream, FuriString* string) {
    UNUSED(stream);
    UNUSED(string);
    return false;
}

Stream* buffered_file_stream_alloc(Storage* storage) {
    UNUSED(storage);
    return NULL;
}

bool buffered_file_stream_open(
    Stream* stream,
    const char* path,
    FS_AccessMode access_mode,
    FS_OpenMode open_mode) {
    UNUSED(stream);
    UNUSED(path);
    UNUSED(access_mode);
    UNUSED(open_mode);
    return false;
}

bool buffered_file_stream_close(Stream* stream) {
    UNUSED(stream);
    return false;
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

/* --- flipper_format ------------------------------------------------------- */
/* The NfcDevice load/save methods; our app never calls them (it has its own
 * .anfc store), so these link but do nothing. */

bool flipper_format_rewind(FlipperFormat* ff) {
    UNUSED(ff);
    return false;
}

bool flipper_format_read_hex(FlipperFormat* ff, const char* key, uint8_t* data, uint16_t size) {
    UNUSED(ff);
    UNUSED(key);
    UNUSED(data);
    UNUSED(size);
    return false;
}

bool flipper_format_write_hex(
    FlipperFormat* ff,
    const char* key,
    const uint8_t* data,
    uint16_t size) {
    UNUSED(ff);
    UNUSED(key);
    UNUSED(data);
    UNUSED(size);
    return false;
}

bool flipper_format_read_uint32(FlipperFormat* ff, const char* key, uint32_t* data, uint16_t size) {
    UNUSED(ff);
    UNUSED(key);
    UNUSED(data);
    UNUSED(size);
    return false;
}

bool flipper_format_write_uint32(
    FlipperFormat* ff,
    const char* key,
    const uint32_t* data,
    uint16_t size) {
    UNUSED(ff);
    UNUSED(key);
    UNUSED(data);
    UNUSED(size);
    return false;
}

bool flipper_format_read_uint(FlipperFormat* ff, const char* key, uint32_t* data, uint16_t size) {
    UNUSED(ff);
    UNUSED(key);
    UNUSED(data);
    UNUSED(size);
    return false;
}

bool flipper_format_write_uint(
    FlipperFormat* ff,
    const char* key,
    const uint32_t* data,
    uint16_t size) {
    UNUSED(ff);
    UNUSED(key);
    UNUSED(data);
    UNUSED(size);
    return false;
}

bool flipper_format_read_string(FlipperFormat* ff, const char* key, FuriString* data) {
    UNUSED(ff);
    UNUSED(key);
    UNUSED(data);
    return false;
}

bool flipper_format_write_string(FlipperFormat* ff, const char* key, FuriString* data) {
    UNUSED(ff);
    UNUSED(key);
    UNUSED(data);
    return false;
}

bool flipper_format_write_string_cstr(FlipperFormat* ff, const char* key, const char* data) {
    UNUSED(ff);
    UNUSED(key);
    UNUSED(data);
    return false;
}

bool flipper_format_write_comment_cstr(FlipperFormat* ff, const char* data) {
    UNUSED(ff);
    UNUSED(data);
    return false;
}
