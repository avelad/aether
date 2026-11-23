/*
 * Greyscale to black and white, adaptively.
 *
 * Shared on purpose: this is the front half of any optical reader, 1D or 2D,
 * and it is where most of the difference between "reads in a lab" and "reads in
 * a room" lives. A single threshold over the whole image fails the moment one
 * side is lit and the other is not, which is the ordinary case for a code on a
 * wall or a phone screen held at an angle.
 *
 * The method is the usual block one: cut the image into 8x8 tiles, take each
 * tile's average, smooth those averages over the 3x3 neighbourhood, and
 * threshold each pixel against its own neighbourhood's average. Cheap -- two
 * passes and no per-pixel window -- and it follows a gradient without being
 * fooled by it.
 *
 * The one trap it has to dodge: a tile with no contrast in it. Such a tile is
 * either entirely inside a module or entirely in the quiet zone, and those want
 * opposite answers -- its own average cannot tell them apart. See the comment
 * at MIN_SPREAD for the rule, and for what happens when it is the wrong way
 * round, which is the mistake this file was written with.
 */
#include "bitmap.h"

#include <stdlib.h>
#include <string.h>

#define BLK        8            /* tile side; 8 is the size everyone converged on */
#define MIN_SPREAD 24    /* below this a tile is all one colour            */

/* A tile's threshold: its mean when it has contrast, a guess from its settled neighbours when not. */
static uint8_t tile_threshold(
    const uint8_t *g, int w, int h, int stride, const uint8_t *avg, int bw, int bx, int by)
{
    int x0 = bx * BLK;
    int y0 = by * BLK;
    int x1 = x0 + BLK > w ? w : x0 + BLK;
    int y1 = y0 + BLK > h ? h : y0 + BLK;
    unsigned sum = 0;
    unsigned n = 0;
    unsigned lo = 255;
    unsigned hi = 0;
    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
            uint8_t v = g[(size_t)y * stride + x];
            sum += v;
            n++;
            if (v < lo) {
                lo = v;
            }
            if (v > hi) {
                hi = v;
            }
        }
    }
    unsigned a;
    if (hi - lo > MIN_SPREAD) {
        a = sum / n;
    } else {
        /* No contrast in this tile, so its own average says nothing:
         * it is either entirely inside a module or entirely in the
         * quiet zone, and those want opposite answers.
         *
         * Half the tile's darkest pixel is the assumption that it is
         * BACKGROUND -- which keeps white paper white, the common case
         * by area. A tile darker than the settled neighbours around it
         * is the other case, and takes their threshold instead, so a
         * tile inside a big dark module stays dark.
         *
         * Getting this backwards -- borrowing the darker neighbour --
         * cascades: one dark tile drags the next under it and the whole
         * symbol reads as one solid block. Which is exactly what it did,
         * and only on the CLEAN images, where tiles really are uniform. */
        a = lo / 2;
        if (bx > 0 && by > 0) {
            unsigned nb =
                (avg[by * bw + bx - 1] + avg[(by - 1) * bw + bx - 1] + 2 * avg[(by - 1) * bw + bx]) / 4;
            if (lo < nb) {
                a = nb;
            }
        }
    }
    return (uint8_t)a;
}

/* Thresholds one tile against the 3x3 average of its neighbourhood. */
static void tile_binarise(
    bin_t *b, const uint8_t *g, int stride, const uint8_t *avg, int bw, int bh, int bx, int by)
{
    int x0 = bx - 1 < 0 ? 0 : bx - 1;
    int x1 = bx + 1 >= bw ? bw - 1 : bx + 1;
    int y0 = by - 1 < 0 ? 0 : by - 1;
    int y1 = by + 1 >= bh ? bh - 1 : by + 1;
    unsigned sum = 0;
    unsigned n = 0;
    for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
            sum += avg[y * bw + x];
            n++;
        }
    }
    unsigned t = sum / n;

    int px0 = bx * BLK;
    int py0 = by * BLK;
    int px1 = px0 + BLK > b->w ? b->w : px0 + BLK;
    int py1 = py0 + BLK > b->h ? b->h : py0 + BLK;
    for (int y = py0; y < py1; y++) {
        for (int x = px0; x < px1; x++) {
            if (g[(size_t)y * stride + x] < t) {
                b->bits[(size_t)y * b->stride + (x >> 3)] |= (uint8_t)(0x80 >> (x & 7));
            }
        }
    }
}

bin_t *bin_from_gray(const uint8_t *g, int w, int h, int stride)
{
    if (!g || w < BLK || h < BLK) {
        return NULL;
    }

    bin_t *b = calloc(1, sizeof *b);
    if (!b) {
        return NULL;
    }
    b->w = w;
    b->h = h;
    b->stride = (w + 7) / 8;
    b->bits = calloc((size_t)b->stride * h, 1);
    if (!b->bits) {
        free(b);
        return NULL;
    }

    int bw = (w + BLK - 1) / BLK;
    int bh = (h + BLK - 1) / BLK;
    uint8_t *avg = calloc((size_t)bw * bh, 1);
    if (!avg) {
        bin_free(b);
        return NULL;
    }

    for (int by = 0; by < bh; by++) {
        for (int bx = 0; bx < bw; bx++) {
            avg[by * bw + bx] = tile_threshold(g, w, h, stride, avg, bw, bx, by);
        }
    }

    for (int by = 0; by < bh; by++) {
        for (int bx = 0; bx < bw; bx++) {
            /* Smooth over the 3x3 neighbourhood so a threshold does not jump at
             * a tile boundary and leave a seam through a module. */
            tile_binarise(b, g, stride, avg, bw, bh, bx, by);
        }
    }

    free(avg);
    return b;
}

void bin_free(bin_t *b)
{
    if (!b) {
        return;
    }
    free(b->bits);
    free(b);
}
