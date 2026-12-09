/* img_j2k against lossless opj_compress vectors: the expected pixels are the
 * formulas the encoder was given (generate_j2k_vectors.py). */
#include "img_j2k.h"
#include "fixtures/j2k-vectors.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

enum { W = 37, H = 23 };

static unsigned rgb565(unsigned r, unsigned g, unsigned b)
{
    return (r >> 3) << 11 | (g >> 2) << 5 | b >> 3;
}

static void lossless(const unsigned char *data, size_t size, int grey)
{
    uint8_t *pixels;
    size_t bytes;
    uint32_t w;
    uint32_t h;
    assert(img_j2k_detect(data, size));
    assert(img_j2k_decode_rgb565(data, size, W, H, &pixels, &bytes, &w, &h));
    assert(w == W && h == H && bytes == W * H * 2);
    const uint16_t *p = (const uint16_t *)pixels;
    for (unsigned y = 0; y < H; y++) {
        for (unsigned x = 0; x < W; x++) {
            unsigned expected = grey ? rgb565((x * 5 + y * 3) % 256, (x * 5 + y * 3) % 256, (x * 5 + y * 3) % 256)
                                     : rgb565((x * 7) % 256, (y * 11) % 256, (x * y) % 256);
            assert(p[y * W + x] == expected);
        }
    }
    free(pixels);
}

int main(void)
{
    lossless(j2k_rgb_j2k, sizeof j2k_rgb_j2k, 0);
    lossless(j2k_rgb_jp2, sizeof j2k_rgb_jp2, 0);
    lossless(j2k_grey_j2k, sizeof j2k_grey_j2k, 1);

    /* Skipping wavelet levels: each one halves the size, rounding up
     * (T.800 B.5), and never past the requested minimum. */
    uint8_t *pixels;
    size_t bytes;
    uint32_t w;
    uint32_t h;
    assert(img_j2k_decode_rgb565(j2k_rgb_j2k, sizeof j2k_rgb_j2k, 10, 6, &pixels, &bytes, &w, &h));
    assert(w == 10 && h == 6);
    free(pixels);
    assert(img_j2k_decode_rgb565(j2k_rgb_j2k, sizeof j2k_rgb_j2k, 19, 12, &pixels, &bytes, &w, &h));
    assert(w == 19 && h == 12);
    free(pixels);

    /* Truncated and foreign data are refused, not decoded as garbage. */
    assert(!img_j2k_decode_rgb565(j2k_rgb_j2k, 40, 1, 1, &pixels, &bytes, &w, &h));
    static const unsigned char jpeg[] = {0xff, 0xd8, 0xff, 0xe0, 0, 0x10};
    assert(!img_j2k_detect(jpeg, sizeof jpeg));
    assert(!img_j2k_decode_rgb565(jpeg, sizeof jpeg, 1, 1, &pixels, &bytes, &w, &h));
    puts("JPEG 2000: lossless J2K/JP2 RGB and greyscale, resolution reduction and truncation vectors passed");
}
