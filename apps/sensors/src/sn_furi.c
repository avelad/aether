/*
 * The Furi and FlipperFormat names the vendored decoders call (furi.h,
 * furi_hal.h, locale/locale.h, lib/flipper_format/flipper_format.h), for an
 * app. A FlipperFormat is the keys a decoder's serialize() wrote, in memory.
 */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "furi.h"
#include "furi_hal.h"
#include "lib/flipper_format/flipper_format.h"
#include "locale/locale.h"

/* ---------------------------------------------------------------- strings */

struct FuriString {
    char *s;
    size_t len, cap;
};

FuriString *furi_string_alloc(void)
{
    FuriString *f = calloc(1, sizeof *f);
    if (f) {
        f->s = calloc(1, 64);
        f->cap = f->s ? 64 : 0;
    }
    return f;
}

void furi_string_free(FuriString *s)
{
    if (s) {
        free(s->s);
        free(s);
    }
}

void furi_string_reset(FuriString *s)
{
    if (s && s->s) {
        s->len = 0;
        s->s[0] = 0;
    }
}

static bool grow(FuriString *s, size_t want)
{
    if (want + 1 <= s->cap) {
        return true;
    }
    size_t cap = s->cap ? s->cap : 64;
    while (cap < want + 1) {
        cap *= 2;
    }
    char *n = realloc(s->s, cap);
    if (!n) {
        return false;
    }
    s->s = n;
    s->cap = cap;
    return true;
}

static int vcat(FuriString *s, const char *fmt, va_list ap)
{
    if (!s || !s->s) {
        return -1;
    }
    va_list again;
    va_copy(again, ap);
    const int n = vsnprintf(NULL, 0, fmt, ap);
    if (n < 0 || !grow(s, s->len + (size_t)n)) {
        va_end(again);
        return -1;
    }
    vsnprintf(s->s + s->len, s->cap - s->len, fmt, again);
    va_end(again);
    s->len += (size_t)n;
    return n;
}

void furi_string_cat(FuriString *s, const char *text)
{
    furi_string_cat_printf(s, "%s", text);
}

void furi_string_set(FuriString *s, const char *text)
{
    furi_string_reset(s);
    furi_string_cat(s, text);
}

int furi_string_printf(FuriString *s, const char *fmt, ...)
{
    furi_string_reset(s);
    va_list ap;
    va_start(ap, fmt);
    const int n = vcat(s, fmt, ap);
    va_end(ap);
    return n;
}

int furi_string_cat_printf(FuriString *s, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    const int n = vcat(s, fmt, ap);
    va_end(ap);
    return n;
}

const char *furi_string_get_cstr(const FuriString *s)
{
    return s && s->s ? s->s : "";
}

/* ------------------------------------------------------- clock and units */

uint32_t furi_hal_rtc_get_timestamp(void)
{
    return 0; /* the app keeps its own times */
}

FuriHalRtcLocaleUnits furi_hal_rtc_get_locale_units(void)
{
    return FuriHalRtcLocaleUnitsMetric;
}

float locale_fahrenheit_to_celsius(float f)
{
    return (f - 32.0f) / 1.8f;
}

float locale_celsius_to_fahrenheit(float c)
{
    return c * 1.8f + 32.0f;
}

void stream_clean(Stream *stream)
{
    (void)stream;
}

/* ------------------------------------------------------------ the format */

#define FF_KEYS  24
#define FF_BYTES 16

typedef struct {
    char key[16];
    uint8_t kind; /* 'u', 'f', 'h' or 's' */
    uint16_t n;
    union {
        uint32_t u;
        float f;
        uint8_t h[FF_BYTES];
    } v;
} ff_item_t;

struct FlipperFormat {
    ff_item_t item[FF_KEYS];
    int count;
};

FlipperFormat *flipper_format_string_alloc(void)
{
    return calloc(1, sizeof(FlipperFormat));
}

void flipper_format_free(FlipperFormat *ff)
{
    free(ff);
}

bool flipper_format_rewind(FlipperFormat *ff)
{
    return ff != NULL;
}

Stream *flipper_format_get_raw_stream(FlipperFormat *ff)
{
    ff->count = 0; /* serialize() cleans the stream first: a new record */
    return NULL;
}

static ff_item_t *put(FlipperFormat *ff, const char *key, uint8_t kind, uint16_t n)
{
    if (!ff || ff->count >= FF_KEYS) {
        return NULL;
    }
    ff_item_t *it = &ff->item[ff->count++];
    memset(it, 0, sizeof *it);
    snprintf(it->key, sizeof it->key, "%s", key);
    it->kind = kind;
    it->n = n;
    return it;
}

static const ff_item_t *get(FlipperFormat *ff, const char *key, uint8_t kind)
{
    for (int i = 0; ff && i < ff->count; i++) {
        if (ff->item[i].kind == kind && strcmp(ff->item[i].key, key) == 0) {
            return &ff->item[i];
        }
    }
    return NULL;
}

bool flipper_format_write_header_cstr(FlipperFormat *ff, const char *filetype, uint32_t version)
{
    (void)filetype;
    (void)version;
    return ff != NULL;
}

bool flipper_format_write_string_cstr(FlipperFormat *ff, const char *key, const char *data)
{
    (void)data; /* the protocol's name and the preset: the app has both */
    return put(ff, key, 's', 0) != NULL;
}

bool flipper_format_write_uint32(FlipperFormat *ff, const char *key, const uint32_t *data, uint16_t n)
{
    ff_item_t *it = n ? put(ff, key, 'u', 1) : NULL;
    if (it) {
        it->v.u = data[0];
    }
    return it != NULL;
}

bool flipper_format_write_float(FlipperFormat *ff, const char *key, const float *data, uint16_t n)
{
    ff_item_t *it = n ? put(ff, key, 'f', 1) : NULL;
    if (it) {
        it->v.f = data[0];
    }
    return it != NULL;
}

bool flipper_format_write_hex(FlipperFormat *ff, const char *key, const uint8_t *data, uint16_t n)
{
    ff_item_t *it = put(ff, key, 'h', n > FF_BYTES ? FF_BYTES : n);
    if (it) {
        memcpy(it->v.h, data, it->n);
    }
    return it != NULL;
}

bool flipper_format_read_uint32(FlipperFormat *ff, const char *key, uint32_t *data, uint16_t n)
{
    const ff_item_t *it = get(ff, key, 'u');
    if (!it || !n) {
        return false;
    }
    data[0] = it->v.u;
    return true;
}

bool flipper_format_read_float(FlipperFormat *ff, const char *key, float *data, uint16_t n)
{
    const ff_item_t *it = get(ff, key, 'f');
    if (!it || !n) {
        return false;
    }
    data[0] = it->v.f;
    return true;
}

bool flipper_format_read_hex(FlipperFormat *ff, const char *key, uint8_t *data, uint16_t n)
{
    const ff_item_t *it = get(ff, key, 'h');
    if (!it || n > it->n) {
        return false;
    }
    memcpy(data, it->v.h, n);
    return true;
}

#if defined(__riscv) && __riscv_xlen == 32
/* A vendored decoder casts a uint64_t to float, which GCC does with libgcc's
 * __floatundisf; the app API has the signed __floatdisf. Halving with the low
 * bit kept as a sticky bit rounds the same as the direct conversion. */
float __floatundisf(unsigned long long x);

float __floatundisf(unsigned long long x)
{
    if (!(x >> 63)) {
        return (float)(long long)x;
    }
    return (float)(long long)((x >> 1) | (x & 1)) * 2.0f;
}
#endif
