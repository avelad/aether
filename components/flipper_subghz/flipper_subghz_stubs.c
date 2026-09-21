/* Link-only stubs for the file format the protocols are written against but
 * this phase never runs. See shim/lib/flipper_format/flipper_format.h.
 *
 * Every vendored protocol carries serialize/deserialize against FlipperFormat,
 * because upstream's .sub files are that format. Our port decodes and stores
 * the raw timings in its own record instead, so nothing calls these -- they
 * exist so the protocols link. They return failure rather than crashing,
 * because a caller that appears later should get "not supported", not a panic
 * on somebody's screen. flipper_nfc keeps the same stubs under the flat
 * spelling; these are the ones only sub-GHz reaches. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lib/flipper_format/flipper_format_i.h"

bool flipper_format_write_header_cstr(
    FlipperFormat* flipper_format,
    const char* filetype,
    const uint32_t version) {
    (void)flipper_format;
    (void)filetype;
    (void)version;
    return false;
}

Stream* flipper_format_get_raw_stream(FlipperFormat* flipper_format) {
    (void)flipper_format;
    return NULL;
}

bool stream_clean(Stream* stream) {
    (void)stream;
    return false;
}
