/* The public front door: an image in, whatever symbols it holds out. */
#include "codes.h"

#include "bitmap.h"
#include "qr_decode.h"
#include "qr_detect.h"

#include <stdlib.h>
#include <string.h>

/* One pass of a 3x3 box blur. Only ever used on a retry: per-pixel noise
 * destroys the run-length ratios the finder search depends on -- five runs of
 * 1:1:3:1:1 become nine runs of nonsense -- and averaging over a neighbourhood
 * puts them back. It costs sharpness, which is why it is not the default: a
 * small symbol needs every edge it has. */
static uint8_t *smoothed(const uint8_t *g, int w, int h, int stride)
{
    uint8_t *o = malloc((size_t)w * h);
    if (!o) return NULL;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            unsigned sum = 0, n = 0;
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++) {
                    int sx = x + dx, sy = y + dy;
                    if (sx < 0 || sy < 0 || sx >= w || sy >= h) continue;
                    sum += g[(size_t)sy * stride + sx];
                    n++;
                }
            o[(size_t)y * w + x] = (uint8_t)(sum / n);
        }
    return o;
}

static int scan_once(const uint8_t *gray, int w, int h, int stride,
                     codes_result_t *out, int max);

int codes_scan_gray(const uint8_t *gray, int w, int h, int stride,
                    codes_result_t *out, int max)
{
    if (!gray || !out || max <= 0 || w <= 0 || h <= 0) return 0;

    int n = scan_once(gray, w, h, stride, out, max);
    if (n > 0) return n;

    /* Nothing found. Try again through a blur, which is the difference between
     * reading a noisy frame and not. Only on failure, so a clean image never
     * pays for it. */
    uint8_t *sm = smoothed(gray, w, h, stride);
    if (!sm) return 0;
    n = scan_once(sm, w, h, w, out, max);
    free(sm);
    return n;
}

static int scan_once(const uint8_t *gray, int w, int h, int stride,
                     codes_result_t *out, int max)
{
    bin_t *b = bin_from_gray(gray, w, h, stride);
    if (!b) return 0;

    /* More slots than the caller asked for symbols: the detector emits two
     * candidate grids per symbol when it finds an alignment pattern, and the
     * dedup below collapses them once one has decoded. */
    qr_symbol_t sym[16];
    int n = qr_detect(b, sym, 16);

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
