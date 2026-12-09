/* FuriString over a growable char buffer. See furi_string.h. */
#include "furi_string.h"
#include "furi.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>

struct FuriString {
    char *buf;
    size_t len; /* strlen(buf) */
    size_t cap; /* allocated bytes, always >= len + 1 */
};

static void furi_string_reserve(FuriString *s, size_t need)
{
    /* need = required capacity in bytes including the NUL. */
    if (s->cap >= need) {
        return;
    }
    size_t cap = s->cap ? s->cap : 16;
    while (cap < need) {
        cap *= 2;
    }
    char *buf = realloc(s->buf, cap);
    furi_check(buf);
    s->buf = buf;
    s->cap = cap;
}

FuriString *furi_string_alloc(void)
{
    FuriString *s = malloc(sizeof(FuriString));
    furi_check(s);
    s->buf = malloc(16);
    furi_check(s->buf);
    s->buf[0] = '\0';
    s->len = 0;
    s->cap = 16;
    return s;
}

void furi_string_free(FuriString *s)
{
    if (s == NULL) {
        return;
    }
    free(s->buf);
    free(s);
}

void furi_string_reset(FuriString *s)
{
    s->buf[0] = '\0';
    s->len = 0;
}

void furi_string_push_back(FuriString *s, char c)
{
    furi_string_reserve(s, s->len + 2);
    s->buf[s->len] = c;
    s->buf[s->len + 1] = '\0';
    s->len++;
}

void furi_string_left(FuriString *s, size_t position)
{
    if (position >= s->len) {
        return;
    }
    s->buf[position] = '\0';
    s->len = position;
}

static void furi_string_vprintf(FuriString *s, size_t at, const char *fmt, va_list ap)
{
    /* Format into the buffer starting at offset `at` (append when at == len).
     * A null format prints nothing; checking it here also tells the compiler,
     * which otherwise sees vsnprintf reached with a possibly null format. */
    if (!fmt) {
        return;
    }
    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap2);
    va_end(ap2);
    if (n < 0) {
        return;
    }
    furi_string_reserve(s, at + (size_t)n + 1);
    vsnprintf(s->buf + at, (size_t)n + 1, fmt, ap);
    s->len = at + (size_t)n;
}

void furi_string_printf(FuriString *s, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    furi_string_vprintf(s, 0, fmt, ap);
    va_end(ap);
}

void furi_string_cat_printf(FuriString *s, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    furi_string_vprintf(s, s->len, fmt, ap);
    va_end(ap);
}

void furi_string_trim(FuriString *s)
{
    static const char *ws = " \t\n\r\v\f";
    size_t start = 0;
    while (start < s->len && strchr(ws, s->buf[start]) != NULL) {
        start++;
    }
    size_t end = s->len;
    while (end > start && strchr(ws, s->buf[end - 1]) != NULL) {
        end--;
    }
    size_t n = end - start;
    if (start > 0) {
        memmove(s->buf, s->buf + start, n);
    }
    s->buf[n] = '\0';
    s->len = n;
}

const char *furi_string_get_cstr(const FuriString *s)
{
    return s->buf;
}

char furi_string_get_char(const FuriString *s, size_t index)
{
    if (index >= s->len) {
        return '\0';
    }
    return s->buf[index];
}

bool furi_string_equal_furi(const FuriString *a, const FuriString *b)
{
    return strcmp(a->buf, b->buf) == 0;
}

bool furi_string_equal_str(const FuriString *a, const char *b)
{
    return strcmp(a->buf, b) == 0;
}

/* --- set: sub-GHz's blocks/generic.c builds a preset name this way ---------- */

void furi_string_set_str(FuriString *s, const char *str)
{
    if (!str) {
        str = "";
    }
    size_t len = strlen(str);
    furi_string_reserve(s, len + 1);
    memcpy(s->buf, str, len + 1);
    s->len = len;
}

void furi_string_set_furi(FuriString *s, const FuriString *other)
{
    furi_string_set_str(s, other ? other->buf : "");
}

/* --- what the file format needs -------------------------------------------
 * See the header: flipper_format parses and builds lines. */

size_t furi_string_size(const FuriString *s)
{
    return s ? s->len : 0;
}

FuriString *furi_string_alloc_vprintf(const char *fmt, va_list args)
{
    FuriString *s = furi_string_alloc();
    if (!fmt) {
        return s;
    }
    va_list copy;
    va_copy(copy, args);
    const int need = vsnprintf(NULL, 0, fmt, copy);
    va_end(copy);
    if (need > 0) {
        furi_string_reserve(s, (size_t)need + 1);
        vsnprintf(s->buf, s->cap, fmt, args);
        s->len = (size_t)need;
    }
    return s;
}

FuriString *furi_string_alloc_printf(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    FuriString *s = furi_string_alloc_vprintf(fmt, args);
    va_end(args);
    return s;
}

FuriString *furi_string_alloc_set_str(const char *str)
{
    FuriString *s = furi_string_alloc();
    furi_string_set_str(s, str);
    return s;
}

FuriString *furi_string_alloc_set_furi(const FuriString *other)
{
    return furi_string_alloc_set_str(other ? other->buf : "");
}

void furi_string_cat_str(FuriString *s, const char *str)
{
    if (!s || !str) {
        return;
    }
    const size_t add = strlen(str);
    if (add == 0) {
        return;
    }
    furi_string_reserve(s, s->len + add + 1);
    memcpy(s->buf + s->len, str, add + 1);
    s->len += add;
}

void furi_string_cat_furi(FuriString *s, const FuriString *other)
{
    furi_string_cat_str(s, other ? other->buf : "");
}

int furi_string_cmp_str(const FuriString *a, const char *b)
{
    return strcmp(a ? a->buf : "", b ? b : "");
}

int furi_string_cmp_furi(const FuriString *a, const FuriString *b)
{
    return furi_string_cmp_str(a, b ? b->buf : "");
}

int furi_string_cmpi_str(const FuriString *a, const char *b)
{
    const char *x = a ? a->buf : "";
    const char *y = b ? b : "";
    /* strcasecmp is a POSIX extension newlib has; spelling it out keeps this
     * file free of feature-test macros. */
    while (*x && *y) {
        const int dx = tolower((unsigned char)*x);
        const int dy = tolower((unsigned char)*y);
        if (dx != dy) {
            return dx - dy;
        }
        x++;
        y++;
    }
    return tolower((unsigned char)*x) - tolower((unsigned char)*y);
}

int furi_string_cmpi_furi(const FuriString *a, const FuriString *b)
{
    return furi_string_cmpi_str(a, b ? b->buf : "");
}

void furi_string_set_char(FuriString *s, size_t index, char c)
{
    if (!s || index >= s->len) {
        return;
    }
    s->buf[index] = c;
}

void furi_string_replace_at(FuriString *s, size_t pos, size_t length, const char *replace)
{
    if (!s || !replace || pos > s->len) {
        return;
    }
    if (pos + length > s->len) {
        length = s->len - pos;
    }

    const size_t add = strlen(replace);
    furi_string_reserve(s, s->len - length + add + 1);
    /* Shift the tail (including its NUL) to where it will end up, then drop the
     * replacement into the gap. */
    memmove(s->buf + pos + add, s->buf + pos + length, s->len - pos - length + 1);
    memcpy(s->buf + pos, replace, add);
    s->len = s->len - length + add;
}

size_t furi_string_search_str(const FuriString *s, const char *needle)
{
    const char *p = strstr(s->buf, needle);
    return p ? (size_t)(p - s->buf) : FURI_STRING_FAILURE;
}
void furi_string_mid(FuriString *s, size_t start, size_t length)
{
    if (start > s->len) {
        start = s->len;
    }
    if (length > s->len - start) {
        length = s->len - start;
    }
    memmove(s->buf, s->buf + start, length);
    s->buf[length] = 0;
    s->len = length;
}
void furi_string_replace_all(FuriString *s, const char *needle, const char *replacement)
{
    size_t from = 0;
    size_t n = strlen(needle);
    size_t r = strlen(replacement);
    if (!n) {
        return;
    }
    while (from <= s->len) {
        const char *p = strstr(s->buf + from, needle);
        if (!p) {
            break;
        }
        size_t at = (size_t)(p - s->buf);
        furi_string_replace_at(s, at, n, replacement);
        from = at + r;
    }
}
