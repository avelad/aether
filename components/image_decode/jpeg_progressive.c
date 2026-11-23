#include "image_decode.h"
#include <stdlib.h>
#include <string.h>
#include "board.h"
#include "esp_heap_caps.h"

/* PROGRESSIVE JPEG IS DECODED HERE, IN SOFTWARE.
 *
 * The P4's JPEG engine and TJPGD both take baseline frames only, and most
 * downloaded album art is progressive (every 800x800 store cover tried). stb_image
 * builds the whole coefficient image before the colour pass, so the peak is
 * about w*h*6 bytes of PSRAM (coefficients plus RGB888) -- 3.8 MB at 800x800 --
 * released before this returns. Asserts are compiled out: a damaged file must
 * fail the decode, not abort the firmware. */
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_NO_FAILURE_STRINGS
#define STBI_ASSERT(x)              ((void)0)
#define STBI_MALLOC(size)           heap_caps_malloc((size), MALLOC_CAP_SPIRAM)
#define STBI_REALLOC(pointer, size) heap_caps_realloc((pointer), (size), MALLOC_CAP_SPIRAM)
#define STBI_FREE(pointer)          free(pointer)
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
/* stb declares APIs for disabled formats without defining them. GCC diagnoses
 * those static declarations at end of translation unit, so this suppression
 * must remain active beyond the include's diagnostic pop. */
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#pragma GCC diagnostic ignored "-Wsign-compare"
#include "../../libraries/stb/stb_image.h"
#pragma GCC diagnostic pop

bool image_decode_jpeg_progressive(const void *encoded, size_t length, image_bitmap_t *out)
{
    memset(out, 0, sizeof *out);
    if (!encoded || !length || length > INT32_MAX) {
        return false;
    }
    int w = 0;
    int h = 0;
    int channels = 0;
    uint8_t *rgb = stbi_load_from_memory(encoded, (int)length, &w, &h, &channels, 3);
    if (!rgb) {
        return false;
    }
    /* PPA-aligned like every other bitmap here, so the fit can use the engine. */
    size_t align = board_ppa_align();
    size_t bytes = (size_t)w * h * 2;
    size_t capacity = (bytes + align - 1) / align * align;
    uint16_t *pixels = heap_caps_aligned_calloc(align, 1, capacity, MALLOC_CAP_SPIRAM);
    if (!pixels) {
        free(rgb);
        return false;
    }
    for (size_t i = 0, count = (size_t)w * h; i < count; i++) {
        const uint8_t *p = rgb + i * 3;
        pixels[i] = (uint16_t)((p[0] & 0xF8) << 8 | (p[1] & 0xFC) << 3 | p[2] >> 3);
    }
    free(rgb);
    out->pixels = (uint8_t *)pixels;
    out->bytes = bytes;
    out->width = (uint32_t)w;
    out->height = (uint32_t)h;
    out->stride = (uint32_t)w * 2;
    out->format = IMAGE_DECODE_RGB565;
    return true;
}
