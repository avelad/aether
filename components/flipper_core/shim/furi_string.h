/* FuriString, shimmed to a small growable char buffer. See flipper_furi_string.c
 *
 * Flipper's FuriString wraps M*LIB's m-string; the NFC stack uses only a handful
 * of its operations (build a line with printf/cat_printf, trim, compare), so a
 * plain malloc-backed buffer is enough. Only the surface the vendored code calls
 * is provided -- extend it as later layers pull in more. */
#pragma once

#include <stddef.h>
#include <stdbool.h>
#include <stdarg.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct FuriString FuriString;

FuriString* furi_string_alloc(void);
void furi_string_free(FuriString* s);
void furi_string_reset(FuriString* s);

/* Append one character. */
void furi_string_push_back(FuriString* s, char c);
/* Keep only the leftmost `position` characters (truncate); no-op if already
 * shorter. Upstream mlib semantics. */
void furi_string_left(FuriString* s, size_t position);

/* Replace the contents. Upstream's furi_string_set is a macro over both forms,
 * the way furi_string_equal below is. */
void furi_string_set_str(FuriString* s, const char* str);
void furi_string_set_furi(FuriString* s, const FuriString* other);

#define furi_string_set(a, b)                    \
    _Generic((b),                                \
        FuriString*: furi_string_set_furi,       \
        const FuriString*: furi_string_set_furi, \
        default: furi_string_set_str)((a), (b))

void furi_string_printf(FuriString* s, const char* fmt, ...);
void furi_string_cat_printf(FuriString* s, const char* fmt, ...);

void furi_string_trim(FuriString* s);

const char* furi_string_get_cstr(const FuriString* s);
char furi_string_get_char(const FuriString* s, size_t index);

bool furi_string_equal_furi(const FuriString* a, const FuriString* b);
bool furi_string_equal_str(const FuriString* a, const char* b);

/* Upstream calls furi_string_equal(s, other) with either a FuriString or a plain
 * C string; dispatch on the second argument's type the way Flipper's macro does.
 * A string literal (char[N]) matches neither FuriString* case and falls to the
 * default (str) branch. */
#define furi_string_equal(a, b)              \
    _Generic((b),                            \
        FuriString*: furi_string_equal_furi, \
        const FuriString*: furi_string_equal_furi, \
        default: furi_string_equal_str)((a), (b))

#ifdef __cplusplus
}
#endif
