#include "image_decode.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "board.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#ifndef AETHER_SIM
#include "driver/ppa.h"
#endif

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
/* `sof` is the JPEG frame marker: 0xC2 is a progressive frame. */
static bool probe(const uint8_t *data, size_t length, uint32_t *w, uint32_t *h, bool *png, uint8_t *sof)
{
    static const uint8_t signature[] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (length >= 33 && !memcmp(data, signature, 8) && be32(data + 8) == 13 &&
        !memcmp(data + 12, "IHDR", 4)) {
        *png = true;
        *sof = 0;
        *w = be32(data + 16);
        *h = be32(data + 20);
        return *w && *h && *w <= 65535 && *h <= 65535;
    }
    *png = false;
    if (length < 4 || data[0] != 255 || data[1] != 216) {
        return false;
    }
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
        uint8_t marker = data[position++];
        if (marker == 216 || marker == 1 || (marker >= 208 && marker <= 215)) {
            continue;
        }
        if (marker == 217 || marker == 218 || position + 2 > length) {
            return false;
        }
        size_t segment = (size_t)data[position] * 256 + data[position + 1];
        if (segment < 2 || segment > length - position) {
            return false;
        }
        if (marker >= 192 && marker <= 207 && marker != 196 && marker != 200 && marker != 204) {
            if (segment < 8) {
                return false;
            }
            *sof = marker;
            *h = (uint32_t)data[position + 3] * 256 + data[position + 4];
            *w = (uint32_t)data[position + 5] * 256 + data[position + 6];
            return *w && *h;
        }
        position += segment;
    }
    return false;
}

static uint8_t *aligned_bitmap(uint32_t w, uint32_t h, unsigned bpp, size_t *capacity)
{
    size_t align = board_ppa_align();
    size_t bytes = (size_t)w * h * bpp;
    *capacity = (bytes + align - 1) / align * align;
    return heap_caps_aligned_calloc(align, 1, *capacity, MALLOC_CAP_SPIRAM);
}

static bool hardware_fit(const image_bitmap_t *source, uint8_t *out, size_t capacity, uint32_t w, uint32_t h)
{
#ifndef AETHER_SIM
    /* SRM has four fractional scale bits. ESP-IDF truncates the requested
     * ratio and may return success after painting only part of this buffer:
     * 500 -> 80 becomes 500 * 2/16 = 62 pixels. Require exact dimensions;
     * other ratios use the yielding worker fallback below. */
    uint32_t sx16 = 16u * w / source->width;
    uint32_t sy16 = 16u * h / source->height;
    unsigned bpp = source->format == IMAGE_DECODE_RGB565 ? 2 : 4;
    if (!sx16 || !sy16 || sx16 >= 256 || sy16 >= 256 || source->width * sx16 != 16u * w ||
        source->height * sy16 != 16u * h || source->stride != source->width * bpp) {
        return false;
    }
    /* A private SRM client covers RGB565 and straight ARGB8888. The driver
     * arbitrates it with the display/camera clients; it is created and used
     * only by the one file worker, so no lazy-init race exists here. */
    static ppa_client_handle_t client;
    if (!client) {
        ppa_client_config_t config = {.oper_type = PPA_OPERATION_SRM, .max_pending_trans_num = 1};
        if (ppa_register_client(&config, &client) != ESP_OK) {
            return false;
        }
    }
    ppa_srm_color_mode_t color =
        source->format == IMAGE_DECODE_RGB565 ? PPA_SRM_COLOR_MODE_RGB565 : PPA_SRM_COLOR_MODE_ARGB8888;
    ppa_srm_oper_config_t op = {0};
    op.in.buffer = source->pixels;
    op.in.pic_w = source->width;
    op.in.pic_h = source->height;
    op.in.block_w = source->width;
    op.in.block_h = source->height;
    op.in.srm_cm = color;
    op.out.buffer = out;
    op.out.buffer_size = capacity;
    op.out.pic_w = w;
    op.out.pic_h = h;
    op.out.srm_cm = color;
    op.scale_x = sx16 / 16.0f;
    op.scale_y = sy16 / 16.0f;
    op.alpha_update_mode = PPA_ALPHA_NO_CHANGE;
    op.mode = PPA_TRANS_MODE_BLOCKING;
    return ppa_do_scale_rotate_mirror(client, &op) == ESP_OK;
#else
    (void)source;
    (void)out;
    (void)capacity;
    (void)w;
    (void)h;
    return false;
#endif
}

static void software_fit(const image_bitmap_t *source, uint8_t *out, uint32_t w, uint32_t h)
{
    unsigned bpp = source->format == IMAGE_DECODE_RGB565 ? 2 : 4;
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t *row = source->pixels + (size_t)((uint64_t)y * source->height / h) * source->stride;
        for (uint32_t x = 0; x < w; x++) {
            memcpy(out + ((size_t)y * w + x) * bpp, row + (uint64_t)x * source->width / w * bpp, bpp);
        }
        if ((y & 31) == 0) {
            vTaskDelay(1);
        }
    }
}

bool image_bitmap_fit(image_bitmap_t *bitmap, uint32_t width, uint32_t height, bool upscale)
{
    if (!bitmap || !bitmap->pixels || !width || !height || width > 1232 || height > 1232) {
        return false;
    }
    uint32_t w = width;
    uint32_t h = (uint32_t)((uint64_t)bitmap->height * width / bitmap->width);
    if (h > height) {
        h = height;
        w = (uint32_t)((uint64_t)bitmap->width * height / bitmap->height);
    }
    if (!w) {
        w = 1;
    }
    if (!h) {
        h = 1;
    }
    if (!upscale && w >= bitmap->width && h >= bitmap->height) {
        return true;
    }
    if (w == bitmap->width && h == bitmap->height) {
        return true;
    }
    unsigned bpp = bitmap->format == IMAGE_DECODE_RGB565 ? 2 : 4;
    size_t capacity = 0;
    uint8_t *out = aligned_bitmap(w, h, bpp, &capacity);
    if (!out) {
        return false;
    }
    bool ok = false;
    if ((uint64_t)bitmap->width > 16ull * w || (uint64_t)bitmap->height > 16ull * h) {
        uint32_t mw = (bitmap->width + 15) / 16;
        uint32_t mh = (bitmap->height + 15) / 16;
        size_t middle_capacity = 0;
        uint8_t *middle = aligned_bitmap(mw, mh, bpp, &middle_capacity);
        image_bitmap_t temporary = {
            .pixels = middle, .width = mw, .height = mh, .stride = mw * bpp, .format = bitmap->format};
        ok = middle && hardware_fit(bitmap, middle, middle_capacity, mw, mh) &&
             hardware_fit(&temporary, out, capacity, w, h);
        free(middle);
    } else {
        ok = hardware_fit(bitmap, out, capacity, w, h);
    }
    if (!ok) {
        software_fit(bitmap, out, w, h);
    }
    free(bitmap->pixels);
    bitmap->pixels = out;
    bitmap->width = w;
    bitmap->height = h;
    bitmap->stride = w * bpp;
    bitmap->bytes = (size_t)bitmap->stride * h;
    return true;
}

static bool decode_file_one(const char *path, const image_file_options_t *options, image_bitmap_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof *out);
    if (!path || !options) {
        return false;
    }
    FILE *file = fopen(path, "rb");
    if (!file) {
        return false;
    }
    size_t length = options->length;
    if (!length) {
        if (fseek(file, 0, SEEK_END) != 0) {
            fclose(file);
            return false;
        }
        long end = ftell(file);
        if (end <= 0 || (uint64_t)end <= options->offset) {
            fclose(file);
            return false;
        }
        length = (size_t)end - options->offset;
    }
    size_t limit = options->encoded_limit ? options->encoded_limit : 4u * 1024u * 1024u;
    if (!length || length > limit || length > 4u * 1024u * 1024u ||
        fseek(file, (long)options->offset, SEEK_SET) != 0) {
        fclose(file);
        return false;
    }
    uint8_t *encoded = heap_caps_malloc(length, MALLOC_CAP_SPIRAM);
    if (!encoded) {
        fclose(file);
        return false;
    }
    size_t got = fread(encoded, 1, length, file);
    fclose(file);
    uint32_t w = 0;
    uint32_t h = 0;
    bool png = false;
    uint8_t sof = 0;
    bool ok = got == length && probe(encoded, got, &w, &h, &png, &sof) &&
              (uint64_t)w * h * (png ? 4u : 2u) <= 12ull * 1024u * 1024u &&
              (!options->source_width || w <= options->source_width) &&
              (!options->source_height || h <= options->source_height);
    if (ok && png) {
        ok = image_decode_png(encoded, got, options->png_format, options->background_rgb, out);
    } else if (ok && sof == 0xC2) {
        ok = image_decode_jpeg_progressive(encoded, got, out);
    } else if (ok) {
        ok = board_jpeg_decode_rgb565(encoded, got, &out->pixels, &out->bytes, &w, &h);
        if (ok) {
            out->width = w;
            out->height = h;
            out->stride = w * 2;
            out->format = IMAGE_DECODE_RGB565;
        }
    }
    free(encoded);
    if (ok && options->fit_width && options->fit_height) {
        ok = image_bitmap_fit(out, options->fit_width, options->fit_height, options->upscale);
    }
    if (!ok) {
        image_bitmap_free(out);
    }
    return ok;
}

bool image_decode_file(const char *path, const image_file_options_t *options, image_bitmap_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof *out);
    if (!path || !options || options->alternate_count > 16) {
        return false;
    }
    if (!options->alternate_names) {
        return decode_file_one(path, options, out);
    }
    for (unsigned i = 0; i < options->alternate_count; i++) {
        char full[1024];
        int size = snprintf(full, sizeof full, options->alternate_suffixes ? "%s%s" : "%s/%s", path,
            options->alternate_names[i]);
        if (size > 0 && (size_t)size < sizeof full && decode_file_one(full, options, out)) {
            return true;
        }
    }
    /* Every name failed. One more lookup says whether their directory is
     * there at all, so a caller can skip everything else that would be in it. */
    if (options->alternate_suffixes) {
        const char *slash = strrchr(path, '/');
        char dir[1024];
        struct stat st;
        if (slash && slash > path && (size_t)(slash - path) < sizeof dir) {
            memcpy(dir, path, (size_t)(slash - path));
            dir[slash - path] = '\0';
            out->directory_absent = stat(dir, &st) != 0;
        }
    }
    return false;
}
