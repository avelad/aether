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
    if (!o) {
        return NULL;
    }
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            unsigned sum = 0;
            unsigned n = 0;
            for (int dy = -1; dy <= 1; dy++) {
                for (int dx = -1; dx <= 1; dx++) {
                    int sx = x + dx;
                    int sy = y + dy;
                    if (sx < 0 || sy < 0 || sx >= w || sy >= h) {
                        continue;
                    }
                    sum += g[(size_t)sy * stride + sx];
                    n++;
                }
            }
            o[(size_t)y * w + x] = (uint8_t)(sum / n);
        }
    }
    return o;
}

static int scan_once(const uint8_t *gray, int w, int h, int stride, codes_result_t *out, int max);

int codes_scan_gray(const uint8_t *gray, int w, int h, int stride, codes_result_t *out, int max)
{
    if (!gray || !out || max <= 0 || w <= 0 || h <= 0) {
        return 0;
    }

    int n = scan_once(gray, w, h, stride, out, max);
    if (n > 0) {
        return n;
    }

    /* Nothing found. Try again through a blur, which is the difference between
     * reading a noisy frame and not. Only on failure, so a clean image never
     * pays for it. */
    codes_yield();               /* the second pass is a whole detector again */
    uint8_t *sm = smoothed(gray, w, h, stride);
    if (!sm) {
        return 0;
    }
    n = scan_once(sm, w, h, w, out, max);
    free(sm);
    return n;
}

static int scan_once(const uint8_t *gray, int w, int h, int stride, codes_result_t *out, int max)
{
    bin_t *b = bin_from_gray(gray, w, h, stride);
    if (!b) {
        return 0;
    }

    /* More slots than the caller asked for symbols: the detector emits two
     * candidate grids per symbol when it finds an alignment pattern, and the
     * dedup below collapses them once one has decoded. */
    qr_symbol_t sym[16];
    int n = qr_detect(b, sym, 16);

    int got = 0;
    for (int i = 0; i < n && got < max; i++) {
        if (qr_decode(b, &sym[i], &out[got])) {
            /* The same symbol can be located twice when several finder triples
             * describe it. Same text in the same place is the same code. */
            bool dup = false;
            for (int k = 0; k < got && !dup; k++) {
                dup = out[k].len == out[got].len && memcmp(out[k].text, out[got].text, out[got].len) == 0;
            }
            if (!dup) {
                got++;
            }
        }
    }

    /* Located but not read. Two things are wrong with a grid like that, and
     * measuring said they are wrong together on exactly the same images.
     *
     * The version is one out. guess_size divides the span between two finder
     * centres by a module width averaged over all three, and under a keystone
     * the span is foreshortened while the average is not -- so the count comes
     * up short, and short by a whole version on thirteen of the eighteen
     * tilted images in the corpus. Every one of those failed to read.
     *
     * And the fourth corner, the one with no finder under it, is where three
     * measured points stop being enough.
     *
     * So try the neighbouring versions too, and let qr_refine put the corner
     * where the pixels say it belongs for each. Reed-Solomon adjudicates, as it
     * does for every other candidate grid here; it has refused every wrong one
     * it has been handed. Only on failure, so a symbol that already read never
     * pays for any of it. */
    static const int VERSION_STEP[3] = {0, 4, -4};
    for (int i = 0; i < n && got == 0; i++) {
        for (int v = 0; v < 3 && got == 0; v++) {
            qr_symbol_t r = sym[i];
            r.size += VERSION_STEP[v];
            if (r.size < 21 || r.size > CODES_MAX_MODULES) {
                continue;
            }
            if (!qr_refine(b, &r)) {
                continue;
            }
            if (qr_decode(b, &r, &out[0])) {
                got = 1;
                continue;
            }
            /* Still unread, and big: find its alignment patterns and map it a
             * cell at a time (qr_piecewise). One homography from four points
             * cannot place the far modules of a 65-module symbol under a
             * strong keystone to within a pixel; measured points around each
             * cell can. */
            if (qr_piecewise(b, &r) && qr_decode(b, &r, &out[0])) {
                got = 1;
            }
        }
    }

    bin_free(b);
    return got;
}

/* Weak, so a platform can replace it and a host build needs nothing. */
__attribute__((weak)) void codes_yield(void)
{
}

int codes_scan_rgb565(const void *pixels, int w, int h, int stride_bytes, codes_result_t *out, int max)
{
    if (!pixels || w <= 0 || h <= 0) {
        return 0;
    }
    uint8_t *g = malloc((size_t)w * h);
    if (!g) {
        return 0;
    }

    const uint8_t *row = pixels;
    for (int y = 0; y < h; y++) {
        if ((y & 63) == 0) {
            codes_yield();      /* greyscaling a whole frame */
        }
        // NOLINTNEXTLINE(bugprone-casting-through-void): RGB565 rows are 2-byte aligned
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
