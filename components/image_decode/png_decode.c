#include "image_decode.h"
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "src/libs/lodepng/lodepng.h"
#include "lvgl.h"
#ifdef AETHER_SIM
#include <zlib.h>
#else
#include "miniz.h"
#endif

typedef struct {
    LodePNGColorMode *color;
    LodePNGColorMode rgba_mode;
    uint8_t *row, *previous, *rgba;
    uint8_t *pixels;
    image_decode_format_t format;
    uint32_t background;
    size_t row_bytes, used;
    uint32_t width, height, y, byte_width;
} rows_t;

static void convert_row(
    uint8_t *out, const uint8_t *rgba, uint32_t width, image_decode_format_t format, uint32_t background)
{
    for (uint32_t x = 0; x < width; x++, rgba += 4) {
        if (format == IMAGE_DECODE_ARGB8888) {
            out[4 * x] = rgba[2];
            out[4 * x + 1] = rgba[1];
            out[4 * x + 2] = rgba[0];
            out[4 * x + 3] = rgba[3];
        } else {
            unsigned a = rgba[3];
            unsigned r = (rgba[0] * a + ((background >> 16) & 255u) * (255u - a)) / 255u;
            unsigned g = (rgba[1] * a + ((background >> 8) & 255u) * (255u - a)) / 255u;
            unsigned b = (rgba[2] * a + (background & 255u) * (255u - a)) / 255u;
            ((uint16_t *)out)[x] = (uint16_t)(((r & 248u) << 8) | ((g & 252u) << 3) | (b >> 3));
        }
    }
}

static unsigned paeth(unsigned a, unsigned b, unsigned c)
{
    int p = (int)a + (int)b - (int)c;
    int da = abs(p - (int)a);
    int db = abs(p - (int)b);
    int dc = abs(p - (int)c);
    if (da <= db && da <= dc) {
        return a;
    }
    if (db <= dc) {
        return b;
    }
    return c;
}

/* PNG 3, section 9: byte filters with zero neighbours at the top/left.
 * Keep the filtered row separate from DEFLATE's 32 KiB history dictionary. */
static bool finish_row(rows_t *rows)
{
    unsigned filter = rows->row[0];
    if (filter > 4 || rows->y >= rows->height) {
        return false;
    }
    uint8_t *row = rows->row + 1;
    for (size_t x = 0; x < rows->row_bytes; x++) {
        unsigned a = x >= rows->byte_width ? row[x - rows->byte_width] : 0;
        unsigned b = rows->previous[x];
        unsigned c = x >= rows->byte_width ? rows->previous[x - rows->byte_width] : 0;
        unsigned prediction;
        if (filter == 1) {
            prediction = a;
        } else if (filter == 2) {
            prediction = b;
        } else if (filter == 3) {
            prediction = (a + b) / 2;
        } else if (filter == 4) {
            prediction = paeth(a, b, c);
        } else {
            prediction = 0;
        }
        row[x] = (uint8_t)(row[x] + prediction);
    }
    if (lodepng_convert(rows->rgba, row, &rows->rgba_mode, rows->color, rows->width, 1)) {
        return false;
    }
    const uint32_t bpp = rows->format == IMAGE_DECODE_RGB565 ? 2 : 4;
    convert_row(rows->pixels + (size_t)rows->y * rows->width * bpp, rows->rgba, rows->width, rows->format,
        rows->background);
    memcpy(rows->previous, row, rows->row_bytes);
    rows->used = 0;
    rows->y++;
    if ((rows->y & 31) == 0) {
        vTaskDelay(1);
    }
    return true;
}

static bool receive_rows(rows_t *rows, const uint8_t *data, size_t length)
{
    while (length) {
        if (rows->y >= rows->height) {
            return false;
        }
        size_t take = rows->row_bytes + 1 - rows->used;
        if (take > length) {
            take = length;
        }
        memcpy(rows->row + rows->used, data, take);
        rows->used += take;
        data += take;
        length -= take;
        if (rows->used == rows->row_bytes + 1 && !finish_row(rows)) {
            return false;
        }
    }
    return true;
}

static bool inflate_rows(const uint8_t *input, size_t length, rows_t *rows)
{
    uint8_t *dictionary = heap_caps_malloc(32768, MALLOC_CAP_SPIRAM);
    if (!dictionary) {
        return false;
    }
    bool ok = false;
#ifdef AETHER_SIM
    /* The host substitutes its native DEFLATE engine, keeping the same row
     * parser and exact output checks used with the chip's ROM implementation. */
    z_stream stream = {0};
    if (inflateInit(&stream) == Z_OK) {
        stream.next_in = (Bytef *)input;
        stream.avail_in = (uInt)length;
        for (;;) {
            stream.next_out = dictionary;
            stream.avail_out = 32768;
            int status = inflate(&stream, Z_NO_FLUSH);
            size_t produced = 32768 - stream.avail_out;
            if (!receive_rows(rows, dictionary, produced)) {
                break;
            }
            if (status == Z_STREAM_END) {
                ok = stream.avail_in == 0;
                break;
            }
            if (status != Z_OK || !produced) {
                break;
            }
        }
        inflateEnd(&stream);
    }
#else
    /* Keep miniz's ~11 KiB state off the task stack. A wrapping 32 KiB
     * dictionary avoids allocating the whole inflated RGBA image. */
    tinfl_decompressor *decoder = heap_caps_calloc(1, sizeof *decoder, MALLOC_CAP_SPIRAM);
    if (decoder) {
        size_t position = 0;
        size_t offset = 0;
        tinfl_init(decoder);
        for (;;) {
            size_t consumed = length - position;
            size_t produced = 32768 - offset;
            tinfl_status status = tinfl_decompress(decoder, input + position, &consumed, dictionary,
                dictionary + offset, &produced, TINFL_FLAG_PARSE_ZLIB_HEADER);
            position += consumed;
            if (!receive_rows(rows, dictionary + offset, produced)) {
                break;
            }
            if (status == TINFL_STATUS_DONE) {
                ok = position == length;
                break;
            }
            if (status != TINFL_STATUS_HAS_MORE_OUTPUT || (!consumed && !produced)) {
                break;
            }
            offset = (offset + produced) & 32767;
        }
        free(decoder);
    }
#endif
    free(dictionary);
    return ok && rows->y == rows->height && rows->used == 0;
}

typedef struct {
    bool image_data;
    bool data_ended;
    bool palette;
    bool transparency;
} chunks_seen_t;
/* One chunk after the header. 1: keep going, 0: IEND, -1: refuse the file. */
static int chunk_take(LodePNGState *state, const uint8_t *data, size_t length, size_t position, size_t size,
    uint8_t *compressed, size_t *compressed_size, chunks_seen_t *seen)
{
    const uint8_t *chunk = data + position;
    if (lodepng_chunk_type_equals(chunk, "IDAT")) {
        if (seen->data_ended) {
            return -1;
        }
        memcpy(compressed + *compressed_size, chunk + 8, size);
        *compressed_size += size;
        seen->image_data = true;
        return 1;
    }
    seen->data_ended = seen->image_data;
    if (lodepng_chunk_type_equals(chunk, "IEND")) {
        return size || !seen->image_data ? -1 : 0;
    }
    bool *once = NULL;
    if (lodepng_chunk_type_equals(chunk, "PLTE")) {
        once = &seen->palette;
    } else if (lodepng_chunk_type_equals(chunk, "tRNS")) {
        once = &seen->transparency;
    } else {
        return lodepng_chunk_ancillary(chunk) ? 1 : -1;
    }
    if (seen->image_data || *once || lodepng_inspect_chunk(state, position, data, length)) {
        return -1;
    }
    *once = true;
    return 1;
}
/* Walk every chunk to IEND, checking CRCs, and gather the IDAT stream. */
static bool chunks_read(
    LodePNGState *state, const uint8_t *data, size_t length, uint8_t *compressed, size_t *compressed_size)
{
    chunks_seen_t seen = {0};
    size_t position = 33;
    while (position <= length && length - position >= 12) {
        const uint8_t *chunk = data + position;
        size_t size = lodepng_chunk_length(chunk);
        if (size > length - position - 12 || lodepng_chunk_check_crc(chunk)) {
            return false;
        }
        int step = chunk_take(state, data, length, position, size, compressed, compressed_size, &seen);
        if (step <= 0) {
            return !step && *compressed_size &&
                   (state->info_png.color.colortype != LCT_PALETTE || seen.palette);
        }
        position += size + 12;
    }
    return false;
}
static bool rows_alloc(rows_t *rows, LodePNGState *state, unsigned w, unsigned h,
    image_decode_format_t format, uint32_t background)
{
    rows->color = &state->info_png.color;
    rows->width = w;
    rows->height = h;
    rows->format = format;
    rows->background = background;
    rows->row_bytes = lodepng_get_raw_size(w, 1, rows->color);
    rows->byte_width = (lodepng_get_bpp(rows->color) + 7) / 8;
    lodepng_color_mode_init(&rows->rgba_mode);
    rows->rgba_mode.colortype = LCT_RGBA;
    rows->rgba_mode.bitdepth = 8;
    rows->row = heap_caps_malloc(rows->row_bytes + 1, MALLOC_CAP_SPIRAM);
    rows->previous = heap_caps_calloc(1, rows->row_bytes, MALLOC_CAP_SPIRAM);
    rows->rgba = heap_caps_malloc((size_t)w * 4, MALLOC_CAP_SPIRAM);
    rows->pixels =
        heap_caps_malloc((size_t)w * h * (format == IMAGE_DECODE_RGB565 ? 2 : 4), MALLOC_CAP_SPIRAM);
    return rows->row && rows->previous && rows->rgba && rows->pixels;
}
static uint8_t *decode_rows(const uint8_t *data, size_t length, image_decode_format_t format,
    uint32_t background, uint32_t *width, uint32_t *height)
{
    LodePNGState state;
    lodepng_state_init(&state);
    unsigned w = 0;
    unsigned h = 0;
    uint8_t *compressed = NULL;
    uint8_t *result = NULL;
    rows_t rows = {0};
    size_t compressed_size = 0;
    unsigned header_error = lodepng_inspect(&w, &h, &state, data, length);
    /* LVGL's full-image decoder rejects 16-bit channels (116) because its
     * intermediate draw buffer is ARGB8888. Its color converter supports
     * them; our row workspace uses the original byte depth. inspect returns
     * 116 before checking the header CRC, so verify that explicitly here. */
    bool header = (!header_error || header_error == 116) && length >= 33 &&
                  !lodepng_chunk_check_crc(data + 8) && state.info_png.interlace_method == 0 && w && h &&
                  w <= 65535 && h <= 65535 && (uint64_t)w * h * 4 <= 12ull * 1024u * 1024u;
    if (header) {
        compressed = heap_caps_malloc(length, MALLOC_CAP_SPIRAM);
    }
    if (compressed && chunks_read(&state, data, length, compressed, &compressed_size) &&
        rows_alloc(&rows, &state, w, h, format, background) &&
        inflate_rows(compressed, compressed_size, &rows)) {
        result = (uint8_t *)rows.pixels;
        rows.pixels = NULL;
        *width = w;
        *height = h;
    }
    free(compressed);
    free(rows.row);
    free(rows.previous);
    free(rows.rgba);
    free(rows.pixels);
    lodepng_state_cleanup(&state);
    return result;
}

static uint8_t *decode_adam7(const uint8_t *data, size_t length, image_decode_format_t format,
    uint32_t background, uint32_t *width, uint32_t *height)
{
    uint8_t *raw = NULL;
    unsigned w = 0;
    unsigned h = 0;
    unsigned error = lodepng_decode32(&raw, &w, &h, data, length);
    /* LVGL's bundled LodePNG returns a local draw buffer whose payload is
     * RGBA. No decoder/cache registration or object access is involved. */
    lv_draw_buf_t *buffer = (lv_draw_buf_t *)raw;
    if (error || !buffer || !buffer->data) {
        if (buffer) {
            lv_draw_buf_destroy(buffer);
        }
        return NULL;
    }
    const uint32_t bpp = format == IMAGE_DECODE_RGB565 ? 2 : 4;
    uint8_t *pixels = heap_caps_malloc((size_t)w * h * bpp, MALLOC_CAP_SPIRAM);
    if (pixels) {
        for (uint32_t y = 0; y < h; y++) {
            convert_row(pixels + (size_t)y * w * bpp, buffer->data + (size_t)y * buffer->header.stride, w,
                format, background);
            if ((y & 31) == 0) {
                vTaskDelay(1);
            }
        }
    }
    lv_draw_buf_destroy(buffer);
    *width = w;
    *height = h;
    return pixels;
}

bool image_decode_png(const void *encoded, size_t length, image_decode_format_t format,
    uint32_t background_rgb, image_bitmap_t *out)
{
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof *out);
    if (!encoded || length < 33 || length > 4u * 1024u * 1024u ||
        (format != IMAGE_DECODE_RGB565 && format != IMAGE_DECODE_ARGB8888)) {
        return false;
    }
    const uint8_t *data = encoded;
    /* Header validation precedes the full-decoder fallback too, so corrupt
     * dimensions cannot request an unbounded draw buffer. */
    LodePNGState state;
    lodepng_state_init(&state);
    unsigned w = 0;
    unsigned h = 0;
    unsigned error = lodepng_inspect(&w, &h, &state, data, length);
    bool valid = (!error || error == 116) && !lodepng_chunk_check_crc(data + 8) && w && h && w <= 65535 &&
                 h <= 65535 && (uint64_t)w * h * 4 <= 12ull * 1024u * 1024u;
    unsigned interlace = state.info_png.interlace_method;
    lodepng_state_cleanup(&state);
    if (!valid) {
        return false;
    }
    uint32_t decoded_w = w;
    uint32_t decoded_h = h;
    uint8_t *pixels = interlace == 0
                          ? decode_rows(data, length, format, background_rgb, &decoded_w, &decoded_h)
                          : decode_adam7(data, length, format, background_rgb, &decoded_w, &decoded_h);
    if (!pixels) {
        return false;
    }
    uint32_t stride = decoded_w * (format == IMAGE_DECODE_RGB565 ? 2 : 4);
    *out = (image_bitmap_t){.pixels = pixels,
        .bytes = (size_t)stride * decoded_h,
        .width = decoded_w,
        .height = decoded_h,
        .stride = stride,
        .format = format};
    return true;
}

void image_bitmap_free(image_bitmap_t *bitmap)
{
    if (bitmap) {
        free(bitmap->pixels);
        memset(bitmap, 0, sizeof *bitmap);
    }
}
