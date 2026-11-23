#pragma once
#include <stddef.h>
#include <string.h>

/* String storage budgets are bytes, including the terminator. Preserve a
 * complete UTF-8 prefix, and keep stranger-supplied text on one storage line. */
static inline void mesh_utf8_copy(char *out, size_t cap, const char *in)
{
    if (!out || !cap) {
        return;
    }
    if (!in) {
        in = "";
    }
    size_t n = strlen(in);
    if (n >= cap) {
        n = cap - 1;
        while (n && ((unsigned char)in[n] & 0xc0u) == 0x80u) {
            n--;
        }
    }
    memmove(out, in, n);
    memset(out + n, 0, cap - n);
    for (size_t i = 0; i < n; i++) {
        if ((unsigned char)out[i] < 0x20u || out[i] == 0x7f) {
            out[i] = ' ';
        }
    }
}
