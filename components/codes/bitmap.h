/* A one-bit image, internal to `codes`. Set means dark, because that is what
 * the symbol is made of and every test in the detector reads better that way. */
#ifndef CODES_BITMAP_H
#define CODES_BITMAP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t *bits;
    int w, h;
    int stride;      /* bytes per row */
} bin_t;

bin_t *bin_from_gray(const uint8_t *gray, int w, int h, int stride);
void bin_free(bin_t *b);

/* Outside the image counts as light: a symbol running off the edge should fail
 * to be found rather than be completed by imagination. */
static inline bool bin_get(const bin_t *b, int x, int y)
{
    if (!b || x < 0 || y < 0 || x >= b->w || y >= b->h) {
        return false;
    }
    return (b->bits[(size_t)y * b->stride + (x >> 3)] >> (7 - (x & 7))) & 1;
}

#endif
