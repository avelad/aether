/* <flipper_format.h>: minimal shim. Flipper's key-value file format backs the
 * NfcDevice load/save methods (the .nfc file on the SD). Our app has its own
 * .anfc store and never invokes Flipper's load/save, so these declarations exist
 * to compile the protocol data files and link -- not to run. The stubs live in
 * flipper_furi_stubs.c. See docs/FLIPPER-NFC-PORT.md. */
#pragma once

#include <stdint.h>
#include <stdbool.h>

#include <furi_string.h>  /* flipper_core */

#ifdef __cplusplus
extern "C" {
#endif

typedef struct FlipperFormat FlipperFormat;

bool flipper_format_rewind(FlipperFormat* flipper_format);

bool flipper_format_read_hex(
    FlipperFormat* flipper_format,
    const char* key,
    uint8_t* data,
    uint16_t data_size);
bool flipper_format_write_hex(
    FlipperFormat* flipper_format,
    const char* key,
    const uint8_t* data,
    uint16_t data_size);

bool flipper_format_read_uint32(
    FlipperFormat* flipper_format,
    const char* key,
    uint32_t* data,
    uint16_t data_size);
bool flipper_format_write_uint32(
    FlipperFormat* flipper_format,
    const char* key,
    const uint32_t* data,
    uint16_t data_size);

/* mf_ultralight's load/save use the width-agnostic uint variants. */
bool flipper_format_read_uint(
    FlipperFormat* flipper_format,
    const char* key,
    uint32_t* data,
    uint16_t data_size);
bool flipper_format_write_uint(
    FlipperFormat* flipper_format,
    const char* key,
    const uint32_t* data,
    uint16_t data_size);

bool flipper_format_read_string(FlipperFormat* flipper_format, const char* key, FuriString* data);
bool flipper_format_write_string(FlipperFormat* flipper_format, const char* key, FuriString* data);
bool flipper_format_write_string_cstr(
    FlipperFormat* flipper_format,
    const char* key,
    const char* data);
bool flipper_format_write_comment_cstr(FlipperFormat* flipper_format, const char* data);

#ifdef __cplusplus
}
#endif
