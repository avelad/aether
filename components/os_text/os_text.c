#include "os_text.h"

#include <stdbool.h>
#include <string.h>

/* A UTF-8 continuation byte is 10xxxxxx; every other byte starts a character. */
static inline bool is_cont(unsigned char c) { return (c & 0xC0) == 0x80; }

uint32_t os_text_char_count(const char *s)
{
    if (!s) return 0;
    uint32_t n = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (!is_cont(*p)) n++;
    }
    return n;
}

size_t os_text_byte_offset(const char *s, uint32_t index)
{
    if (!s) return 0;
    uint32_t seen = 0;
    const unsigned char *p = (const unsigned char *)s;
    for (; *p; p++) {
        if (is_cont(*p)) continue;
        if (seen == index) return (size_t)((const char *)p - s);
        seen++;
    }
    return (size_t)((const char *)p - s);   /* past the end clamps to strlen */
}

size_t os_text_slice(const char *s, uint32_t from, uint32_t to, char *out, size_t n)
{
    if (!out || n == 0) return 0;
    out[0] = '\0';
    if (!s || to <= from) return 0;

    size_t a = os_text_byte_offset(s, from);
    size_t b = os_text_byte_offset(s, to);
    if (b <= a) return 0;

    size_t len = b - a;
    if (len > n - 1) {
        /* Back off to a character boundary so a short buffer truncates
         * cleanly instead of leaving a half-encoded tail. */
        len = n - 1;
        while (len > 0 && is_cont((unsigned char)s[a + len])) len--;
    }
    memcpy(out, s + a, len);
    out[len] = '\0';
    return len;
}

size_t os_text_remove(char *s, uint32_t from, uint32_t to)
{
    if (!s) return 0;
    size_t total = strlen(s);
    if (to <= from) return total;

    size_t a = os_text_byte_offset(s, from);
    size_t b = os_text_byte_offset(s, to);
    if (b <= a) return total;

    memmove(s + a, s + b, total - b + 1);   /* +1 carries the terminator */
    return total - (b - a);
}
