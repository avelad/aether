/* The public front door: an image in, whatever symbols it holds out. */
#include "codes.h"

#include "bitmap.h"
#include "qr_decode.h"
#include "qr_detect.h"

#include <stdlib.h>
#include <string.h>

int codes_scan_gray(const uint8_t *gray, int w, int h, int stride,
                    codes_result_t *out, int max)
{
    if (!gray || !out || max <= 0 || w <= 0 || h <= 0) return 0;

    bin_t *b = bin_from_gray(gray, w, h, stride);
    if (!b) return 0;

    qr_symbol_t sym[8];
    int n = qr_detect(b, sym, max < 8 ? max : 8);

    int got = 0;
    for (int i = 0; i < n && got < max; i++)
        if (qr_decode(b, &sym[i], &out[got])) {
            /* The same symbol can be located twice when several finder triples
             * describe it. Same text in the same place is the same code. */
            bool dup = false;
            for (int k = 0; k < got && !dup; k++)
                dup = out[k].len == out[got].len &&
                      memcmp(out[k].text, out[got].text, out[got].len) == 0;
            if (!dup) got++;
        }

    bin_free(b);
    return got;
}

int codes_scan_rgb565(const void *pixels, int w, int h, int stride_bytes,
                      codes_result_t *out, int max)
{
    if (!pixels || w <= 0 || h <= 0) return 0;
    uint8_t *g = malloc((size_t)w * h);
    if (!g) return 0;

    const uint8_t *row = pixels;
    for (int y = 0; y < h; y++) {
        const uint16_t *p = (const uint16_t *)(const void *)row;
        for (int x = 0; x < w; x++) {
            uint16_t v = p[x];
            /* 5-6-5 widened, then the usual luma weights. Integer throughout:
             * this runs per pixel on a camera frame. */
            unsigned r = ((v >> 11) & 0x1f) << 3;
            unsigned gr = ((v >> 5) & 0x3f) << 2;
            unsigned bl = (v & 0x1f) << 3;
            g[(size_t)y * w + x] = (uint8_t)((77 * r + 150 * gr + 29 * bl) >> 8);
        }
        row += stride_bytes;
    }

    int n = codes_scan_gray(g, w, h, w, out, max);
    free(g);
    return n;
}
