#include "gallery_image.h"
#include "image_decode.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define FILE_MAX    (4u * 1024u * 1024u)
#define DECODE_MAX  (12ull * 1024u * 1024u)
#define SCAN_PIXELS (360ull * 640u)
#define SCAN_DIM    960u
#define SCAN_PAD    16

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static bool dimensions(const uint8_t *data, size_t length, uint32_t *w, uint32_t *h, bool *png)
{
    static const uint8_t signature[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (length >= 33 && !memcmp(data, signature, 8) && be32(data + 8) == 13 &&
        !memcmp(data + 12, "IHDR", 4)) {
        *png = true;
        *w = be32(data + 16);
        *h = be32(data + 20);
        return *w && *h && *w <= 65535 && *h <= 65535;
    }
    if (length < 4 || data[0] != 255 || data[1] != 216) {
        return false;
    }
    *png = false;
    size_t position = 2;
    while (position + 4 <= length) {
        if (data[position++] != 255) {
            return false;
        }
        while (position < length && data[position] == 255) {
            position++;
        }
        if (position >= length) {
            return false;
        }
        const uint8_t marker = data[position++];
        if (marker == 216 || marker == 1 || (marker >= 208 && marker <= 215)) {
            continue;
        }
        if (marker == 217 || marker == 218 || position + 2 > length) {
            return false;
        }
        const size_t segment = (size_t)data[position] * 256 + data[position + 1];
        if (segment < 2 || segment > length - position) {
            return false;
        }
        if (marker >= 192 && marker <= 207 && marker != 196 && marker != 200 && marker != 204) {
            if (segment < 8) {
                return false;
            }
            *h = (uint32_t)data[position + 3] * 256 + data[position + 4];
            *w = (uint32_t)data[position + 5] * 256 + data[position + 6];
            return *w && *h;
        }
        position += segment;
    }
    return false;
}

static uint8_t *aligned_pixels(uint32_t w, uint32_t h, size_t *capacity)
{
    const size_t align = board_ppa_align();
    const size_t bytes = (size_t)w * h * 2;
    *capacity = (bytes + align - 1) / align * align;
    return heap_caps_aligned_calloc(align, 1, *capacity, MALLOC_CAP_SPIRAM);
}

/* Used only on the image worker when the hardware declines. No resampling is
 * left in an LVGL image transform, including on the host and unusual sizes. */
static void fit_software(
    const uint16_t *src, uint32_t sw, uint32_t sh, uint16_t *dst, uint32_t dw, uint32_t dh)
{
    uint32_t ow = dw;
    uint32_t oh = (uint32_t)((uint64_t)sh * dw / sw);
    if (oh > dh) {
        oh = dh;
        ow = (uint32_t)((uint64_t)sw * dh / sh);
    }
    if (!ow) {
        ow = 1;
    }
    if (!oh) {
        oh = 1;
    }
    const uint32_t x0 = (dw - ow) / 2;
    const uint32_t y0 = (dh - oh) / 2;
    for (uint32_t y = 0; y < oh; y++) {
        const uint16_t *row = src + (size_t)((uint64_t)y * sh / oh) * sw;
        uint16_t *out = dst + (size_t)(y + y0) * dw + x0;
        for (uint32_t x = 0; x < ow; x++) {
            out[x] = row[(uint64_t)x * sw / ow];
        }
        if ((y & 31) == 0) {
            vTaskDelay(1);
        }
    }
}

static bool fit(
    const uint8_t *src, uint32_t sw, uint32_t sh, uint8_t *dst, size_t capacity, uint32_t dw, uint32_t dh)
{
    if (board_ppa_init()) {
        /* P4 SRM's scale fraction has four bits: its minimum is 1/16. Two
         * passes keep a large camera image on the engine for small thumbnails. */
        if ((uint64_t)sw > 16ull * dw || (uint64_t)sh > 16ull * dh) {
            const uint32_t mw = (sw + 15) / 16;
            const uint32_t mh = (sh + 15) / 16;
            size_t middle_capacity = 0;
            uint8_t *middle = aligned_pixels(mw, mh, &middle_capacity);
            bool ok = middle && board_ppa_fit(src, sw, sh, middle, middle_capacity, mw, mh, 0) &&
                      board_ppa_fit(middle, mw, mh, dst, capacity, dw, dh, 0);
            free(middle);
            if (ok) {
                return true;
            }
        } else if (board_ppa_fit(src, sw, sh, dst, capacity, dw, dh, 0)) {
            return true;
        }
    }
    fit_software((const uint16_t *)src, sw, sh, (uint16_t *)dst, dw, dh);
    return true;
}

static uint8_t *decode_png(const uint8_t *data, size_t length, uint32_t *w, uint32_t *h)
{
    image_bitmap_t bitmap = {0};
    if (!image_decode_png(data, length, IMAGE_DECODE_RGB565, 0xffffff, &bitmap)) {
        return NULL;
    }
    *w = bitmap.width;
    *h = bitmap.height;
    return bitmap.pixels;
}

static void scan_copy(const uint8_t *pixels, uint32_t w, uint32_t h, gallery_image_t *out)
{
    uint32_t factor = 1;
    while ((uint64_t)(w / factor) * (h / factor) > SCAN_PIXELS || w / factor > SCAN_DIM ||
           h / factor > SCAN_DIM) {
        factor++;
    }
    const uint32_t dw = w / factor;
    const uint32_t dh = h / factor;
    if (!dw || !dh) {
        return;
    }
    uint8_t *small = NULL;
    size_t small_capacity = 0;
    if (factor > 1) {
        small = aligned_pixels(dw, dh, &small_capacity);
        if (small) {
            fit(pixels, w, h, small, small_capacity, dw, dh);
            pixels = small;
            w = dw;
            factor = 1;
        }
    }
    const uint32_t gw = dw + 2 * SCAN_PAD;
    const uint32_t gh = dh + 2 * SCAN_PAD;
    uint8_t *gray = heap_caps_malloc((size_t)gw * gh, MALLOC_CAP_SPIRAM);
    if (!gray) {
        free(small);
        return;
    }
    memset(gray, 255, (size_t)gw * gh);
    /* The PPA reduces large pictures first. Allocation pressure retains the
     * bounded box-filter fallback; neither path runs on the UI task. */
    for (uint32_t y = 0; y < dh; y++) {
        uint8_t *row = gray + (size_t)(y + SCAN_PAD) * gw + SCAN_PAD;
        for (uint32_t x = 0; x < dw; x++) {
            uint32_t sum = 0;
            for (uint32_t yy = 0; yy < factor; yy++) {
                const uint16_t *p = (const uint16_t *)pixels + (size_t)(y * factor + yy) * w + x * factor;
                for (uint32_t xx = 0; xx < factor; xx++) {
                    const uint16_t v = p[xx];
                    sum +=
                        (77u * ((v >> 11) << 3) + 150u * (((v >> 5) & 63u) << 2) + 29u * ((v & 31u) << 3)) >>
                        8;
                }
            }
            row[x] = (uint8_t)(sum / (factor * factor));
        }
        if ((y & 31) == 0) {
            vTaskDelay(1);
        }
    }
    out->gray = gray;
    out->gray_width = (int)gw;
    out->gray_height = (int)gh;
    free(small);
}

bool gallery_image_load(
    const char *path, uint32_t width, uint32_t height, bool thumbnail, bool scan, gallery_image_t *out)
{
    memset(out, 0, sizeof *out);
    if (!path || !width || !height || width > 1232 || height > 1232) {
        return false;
    }
    FILE *file = fopen(path, "rb");
    if (!file) {
        return false;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return false;
    }
    const long length = ftell(file);
    if (length <= 0 || length > (long)FILE_MAX || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return false;
    }
    uint8_t *data = heap_caps_malloc((size_t)length, MALLOC_CAP_SPIRAM);
    if (!data) {
        fclose(file);
        return false;
    }
    const size_t got = fread(data, 1, (size_t)length, file);
    fclose(file);
    uint32_t w = 0;
    uint32_t h = 0;
    bool png = false;
    if (got != (size_t)length || !dimensions(data, got, &w, &h, &png) ||
        (uint64_t)w * h * (png ? 4u : 2u) > DECODE_MAX) {
        free(data);
        return false;
    }
    uint8_t *pixels = NULL;
    size_t bytes = 0;
    if (png) {
        pixels = decode_png(data, got, &w, &h);
    } else if (!board_jpeg_decode_rgb565(data, got, &pixels, &bytes, &w, &h)) {
        pixels = NULL;
    }
    free(data);
    if (!pixels) {
        return false;
    }
    out->original_width = w;
    out->original_height = h;
    out->png = png;
    if (scan) {
        scan_copy(pixels, w, h, out);
    }
    if (!thumbnail && w <= width && h <= height) {
        out->pixels = pixels;
        out->width = w;
        out->height = h;
        out->bytes = (size_t)w * h * 2;
    } else {
        size_t capacity = 0;
        out->pixels = aligned_pixels(width, height, &capacity);
        if (out->pixels) {
            fit(pixels, w, h, out->pixels, capacity, width, height);
        }
        free(pixels);
        if (!out->pixels) {
            gallery_image_free(out);
            return false;
        }
        out->width = width;
        out->height = height;
        out->bytes = (size_t)width * height * 2;
    }
    return true;
}

void gallery_image_free(gallery_image_t *image)
{
    if (!image) {
        return;
    }
    free(image->pixels);
    free(image->gray);
    memset(image, 0, sizeof *image);
}
