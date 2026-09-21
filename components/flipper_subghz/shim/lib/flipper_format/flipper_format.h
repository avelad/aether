/* <lib/flipper_format/flipper_format.h>: the same link-only shim the NFC port
 * uses (components/flipper_nfc/shim/flipper_format.h), reached under the
 * lib-relative spelling lib/subghz uses.
 *
 * Flipper's key-value text format is what a .sub file is, and every protocol's
 * serialize/deserialize is written against it. Our port DECODES through those
 * protocols and stores what it finds in its own .asub records, so the format is
 * needed at compile time and never at run time. The stubs are flipper_nfc's --
 * one definition, two headers -- plus the two entry points only sub-GHz calls.
 *
 * This is the piece to replace for real when .sub interchange with a Flipper
 * lands; see docs/SUBGHZ-PORT.md. */
#pragma once

#include <stdint.h>
#include <stdbool.h>

#include "furi_string.h"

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

bool flipper_format_read_string(FlipperFormat* flipper_format, const char* key, FuriString* data);
bool flipper_format_write_string(FlipperFormat* flipper_format, const char* key, FuriString* data);
bool flipper_format_write_string_cstr(
    FlipperFormat* flipper_format,
    const char* key,
    const char* data);
bool flipper_format_write_comment_cstr(FlipperFormat* flipper_format, const char* data);

/* Sub-GHz only: a .sub file opens with a type/version header. */
bool flipper_format_write_header_cstr(
    FlipperFormat* flipper_format,
    const char* filetype,
    const uint32_t version);

#ifdef __cplusplus
}
#endif
