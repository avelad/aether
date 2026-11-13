#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    IMAGE_DECODE_RGB565,
    IMAGE_DECODE_ARGB8888, /* LVGL memory order: B, G, R, A; straight alpha. */
} image_decode_format_t;

typedef struct {
    uint8_t *pixels;
    size_t bytes;
    uint32_t width,height,stride;
    image_decode_format_t format;
    /* Set on a failed image_decode_file() with alternate_suffixes when the
     * path's directory does not exist either: nothing else in it does. */
    bool directory_absent;
} image_bitmap_t;

/* Decode on a background worker, after LVGL initialization. No object or cache
 * API, shared job state, file I/O, image fitting or QR analysis lives here.
 * RGB565 composites over background_rgb (0xRRGGBB); ARGB8888 preserves alpha.
 * Input <= 4 MiB, dimensions <= 65,535 and <= 3,145,728 pixels. Non-interlaced
 * PNG uses bounded rows and ROM DEFLATE. Adam7 uses bundled LodePNG (8-bit).
 * The caller owns the result. Failure leaves it empty. Calls are independent. */
bool image_decode_png(const void *encoded,size_t length,image_decode_format_t format,
                      uint32_t background_rgb,image_bitmap_t *out);
/* Progressive JPEG (SOF2) in software, to RGB565; worker-only. Baseline JPEG
 * goes to board_jpeg_decode_rgb565() instead. */
bool image_decode_jpeg_progressive(const void *encoded,size_t length,image_bitmap_t *out);
void image_bitmap_free(image_bitmap_t *bitmap);

typedef struct {
    uint32_t offset,length; /* zero length: whole file; otherwise an embedded image */
    uint32_t encoded_limit; /* zero: 4 MiB */
    uint32_t source_width,source_height; /* optional maximum source dimensions */
    uint32_t fit_width,fit_height; /* zero: retain the original size */
    bool upscale;
    image_decode_format_t png_format;
    uint32_t background_rgb;
    const char *const *alternate_names; /* optional names relative to path (a directory) */
    uint8_t alternate_count; /* <= 16; names must outlive the request, typically static const */
    bool alternate_suffixes; /* alternates are appended to path as it is: "<path>.jpg" */
} image_file_options_t;

/* These two functions are worker-only and use no LVGL object/cache APIs.
 * Baseline JPEG uses the board codec, progressive JPEG the software decoder;
 * both return RGB565. PNG uses the shared decoder.
 * Fit uses the PPA for both formats, with a yielding CPU fallback. */
bool image_decode_file(const char *path,const image_file_options_t *options,image_bitmap_t *out);
bool image_bitmap_fit(image_bitmap_t *bitmap,uint32_t width,uint32_t height,bool upscale);

typedef void (*image_decode_done_t)(uint32_t request,image_bitmap_t *bitmap,void *user);
/* Submit/cancel run on the UI task. One background worker, 32 bounded requests.
 * Completion runs on an LVGL timer, never on the worker. An empty bitmap means
 * failure. Move the bitmap and clear it to retain ownership in a callback;
 * anything left in it is freed afterwards. Cancellation suppresses callbacks,
 * including when the worker is already decoding. A zero request means busy. */
uint32_t image_decode_submit(const char *path,const image_file_options_t *options,
                             image_decode_done_t done,void *user);
void image_decode_cancel(uint32_t request);

#ifdef __cplusplus
}
#endif
