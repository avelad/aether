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
#define FURI_STRING_FAILURE ((size_t)-1)
size_t furi_string_search_str(const FuriString *s, const char *needle);
void furi_string_mid(FuriString *s, size_t start, size_t length);
void furi_string_replace_all(FuriString *s, const char *needle, const char *replacement);

FuriString *furi_string_alloc(void);
void furi_string_free(FuriString *s);
void furi_string_reset(FuriString *s);

/* Append one character. */
void furi_string_push_back(FuriString *s, char c);
/* Keep only the leftmost `position` characters (truncate); no-op if already
 * shorter. Upstream mlib semantics. */
void furi_string_left(FuriString *s, size_t position);

/* Replace the contents. Upstream's furi_string_set is a macro over both forms,
 * the way furi_string_equal below is. */
void furi_string_set_str(FuriString *s, const char *str);
void furi_string_set_furi(FuriString *s, const FuriString *other);

#define furi_string_set(a, b)                     \
    _Generic((b),                                 \
        FuriString *: furi_string_set_furi,       \
        const FuriString *: furi_string_set_furi, \
        default: furi_string_set_str)((a), (b))

void furi_string_printf(FuriString *s, const char *fmt, ...);
void furi_string_cat_printf(FuriString *s, const char *fmt, ...);

/* --- what the file format needs on top of what NFC needed ------------------
 * flipper_format parses and builds lines, so it wants length, comparison,
 * concatenation and in-place character edits. Same spellings and semantics as
 * upstream's m-string wrappers, including the _Generic dispatch. */
size_t furi_string_size(const FuriString *s);

FuriString *furi_string_alloc_printf(const char *fmt, ...);
FuriString *furi_string_alloc_vprintf(const char *fmt, va_list args);
FuriString *furi_string_alloc_set_str(const char *str);
FuriString *furi_string_alloc_set_furi(const FuriString *other);

#define furi_string_alloc_set(a)                        \
    _Generic((a),                                       \
        FuriString *: furi_string_alloc_set_furi,       \
        const FuriString *: furi_string_alloc_set_furi, \
        default: furi_string_alloc_set_str)((a))

void furi_string_cat_str(FuriString *s, const char *str);
void furi_string_cat_furi(FuriString *s, const FuriString *other);

#define furi_string_cat(a, b)                     \
    _Generic((b),                                 \
        FuriString *: furi_string_cat_furi,       \
        const FuriString *: furi_string_cat_furi, \
        default: furi_string_cat_str)((a), (b))

/* Negative, zero or positive, like strcmp. */
int furi_string_cmp_str(const FuriString *a, const char *b);
int furi_string_cmp_furi(const FuriString *a, const FuriString *b);

#define furi_string_cmp(a, b)                     \
    _Generic((b),                                 \
        FuriString *: furi_string_cmp_furi,       \
        const FuriString *: furi_string_cmp_furi, \
        default: furi_string_cmp_str)((a), (b))

/* Case-insensitive. */
int furi_string_cmpi_str(const FuriString *a, const char *b);
int furi_string_cmpi_furi(const FuriString *a, const FuriString *b);

#define furi_string_cmpi(a, b)                     \
    _Generic((b),                                  \
        FuriString *: furi_string_cmpi_furi,       \
        const FuriString *: furi_string_cmpi_furi, \
        default: furi_string_cmpi_str)((a), (b))

void furi_string_set_char(FuriString *s, size_t index, char c);
/* Replace `length` characters at `pos` with `replace`. */
void furi_string_replace_at(FuriString *s, size_t pos, size_t length, const char *replace);

void furi_string_trim(FuriString *s);

const char *furi_string_get_cstr(const FuriString *s);
char furi_string_get_char(const FuriString *s, size_t index);

bool furi_string_equal_furi(const FuriString *a, const FuriString *b);
bool furi_string_equal_str(const FuriString *a, const char *b);

/* Upstream calls furi_string_equal(s, other) with either a FuriString or a plain
 * C string; dispatch on the second argument's type the way Flipper's macro does.
 * A string literal (char[N]) matches neither FuriString* case and falls to the
 * default (str) branch. */
#define furi_string_equal(a, b)                     \
    _Generic((b),                                   \
        FuriString *: furi_string_equal_furi,       \
        const FuriString *: furi_string_equal_furi, \
        default: furi_string_equal_str)((a), (b))

#ifdef __cplusplus
}
#endif
