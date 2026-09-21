/* FuriString over a growable char buffer. See furi_string.h. */
#include "furi_string.h"
#include "furi.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

struct FuriString {
    char* buf;
    size_t len; /* strlen(buf) */
    size_t cap; /* allocated bytes, always >= len + 1 */
};

static void furi_string_reserve(FuriString* s, size_t need) {
    /* need = required capacity in bytes including the NUL. */
    if(s->cap >= need) return;
    size_t cap = s->cap ? s->cap : 16;
    while(cap < need) cap *= 2;
    char* buf = realloc(s->buf, cap);
    furi_check(buf);
    s->buf = buf;
    s->cap = cap;
}

FuriString* furi_string_alloc(void) {
    FuriString* s = malloc(sizeof(FuriString));
    furi_check(s);
    s->buf = malloc(16);
    furi_check(s->buf);
    s->buf[0] = '\0';
    s->len = 0;
    s->cap = 16;
    return s;
}

void furi_string_free(FuriString* s) {
    if(s == NULL) return;
    free(s->buf);
    free(s);
}

void furi_string_reset(FuriString* s) {
    s->buf[0] = '\0';
    s->len = 0;
}

void furi_string_push_back(FuriString* s, char c) {
    furi_string_reserve(s, s->len + 2);
    s->buf[s->len] = c;
    s->buf[s->len + 1] = '\0';
    s->len++;
}

void furi_string_left(FuriString* s, size_t position) {
    if(position >= s->len) return;
    s->buf[position] = '\0';
    s->len = position;
}

static void furi_string_vprintf(FuriString* s, size_t at, const char* fmt, va_list ap) {
    /* Format into the buffer starting at offset `at` (append when at == len). */
    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap2);
    va_end(ap2);
    if(n < 0) return;
    furi_string_reserve(s, at + (size_t)n + 1);
    vsnprintf(s->buf + at, (size_t)n + 1, fmt, ap);
    s->len = at + (size_t)n;
}

void furi_string_printf(FuriString* s, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    furi_string_vprintf(s, 0, fmt, ap);
    va_end(ap);
}

void furi_string_cat_printf(FuriString* s, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    furi_string_vprintf(s, s->len, fmt, ap);
    va_end(ap);
}

void furi_string_trim(FuriString* s) {
    static const char* ws = " \t\n\r\v\f";
    size_t start = 0;
    while(start < s->len && strchr(ws, s->buf[start]) != NULL) start++;
    size_t end = s->len;
    while(end > start && strchr(ws, s->buf[end - 1]) != NULL) end--;
    size_t n = end - start;
    if(start > 0) memmove(s->buf, s->buf + start, n);
    s->buf[n] = '\0';
    s->len = n;
}

const char* furi_string_get_cstr(const FuriString* s) {
    return s->buf;
}

char furi_string_get_char(const FuriString* s, size_t index) {
    if(index >= s->len) return '\0';
    return s->buf[index];
}

bool furi_string_equal_furi(const FuriString* a, const FuriString* b) {
    return strcmp(a->buf, b->buf) == 0;
}

bool furi_string_equal_str(const FuriString* a, const char* b) {
    return strcmp(a->buf, b) == 0;
}

/* --- set: sub-GHz's blocks/generic.c builds a preset name this way ---------- */

void furi_string_set_str(FuriString* s, const char* str) {
    if(!str) str = "";
    size_t len = strlen(str);
    furi_string_reserve(s, len + 1);
    memcpy(s->buf, str, len + 1);
    s->len = len;
}

void furi_string_set_furi(FuriString* s, const FuriString* other) {
    furi_string_set_str(s, other ? other->buf : "");
}
