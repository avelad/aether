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

/* --- the keystore, absent on purpose ---------------------------------------
 *
 * Nice FloR-S is a ROLLING code, and it is registered anyway: its feed() needs
 * nothing but the timing stream, so we can recognise the frame and tell the
 * person what they are pointing at. Only the pretty-printed serial number goes
 * through the rainbow table, and only from get_string().
 *
 * These two make that safe rather than merely linkable. The file name is NULL,
 * which the protocol checks before every lookup, so the serial it prints is
 * not meaningful -- the protocol NAME and the raw key are, and those are what
 * the app shows. Decrypting a rolling code would need the manufacturer
 * keystore (an AES file and the storage stack behind it) and would still not
 * let us replay one: the receiver rejects a counter it has already seen. */
const char* subghz_environment_get_nice_flor_s_rainbow_table_file_name(void* environment) {
    (void)environment;
    return NULL;
}

bool subghz_keystore_raw_get_data(const char* file_name, size_t offset, uint8_t* data, size_t len) {
    (void)file_name;
    (void)offset;
    (void)data;
    (void)len;
    return false;
}
