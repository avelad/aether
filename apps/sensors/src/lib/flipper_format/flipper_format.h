/*
 * FlipperFormat as a list of keys and values in memory (sn_furi.c). Each
 * vendored decoder says what it decoded through its own serialize(), the way
 * Flipper saves it; the app reads the keys back (sn_decode.c).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../toolbox/stream/stream.h"

typedef struct FlipperFormat FlipperFormat;

FlipperFormat *flipper_format_string_alloc(void);
void flipper_format_free(FlipperFormat *ff);
bool flipper_format_rewind(FlipperFormat *ff);
Stream *flipper_format_get_raw_stream(FlipperFormat *ff);

bool flipper_format_write_header_cstr(FlipperFormat *ff, const char *filetype, uint32_t version);
bool flipper_format_write_string_cstr(FlipperFormat *ff, const char *key, const char *data);
bool flipper_format_write_uint32(FlipperFormat *ff, const char *key, const uint32_t *data, uint16_t n);
bool flipper_format_write_float(FlipperFormat *ff, const char *key, const float *data, uint16_t n);
bool flipper_format_write_hex(FlipperFormat *ff, const char *key, const uint8_t *data, uint16_t n);

bool flipper_format_read_uint32(FlipperFormat *ff, const char *key, uint32_t *data, uint16_t n);
bool flipper_format_read_float(FlipperFormat *ff, const char *key, float *data, uint16_t n);
bool flipper_format_read_hex(FlipperFormat *ff, const char *key, uint8_t *data, uint16_t n);
