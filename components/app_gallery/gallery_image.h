#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Owned pixels, already fitted for a 1:1 LVGL draw. No image decoder/cache or
 * object API is used by this worker seam. PNG decoding belongs to image_decode;
 * fitting, white-background display and the QR copy belong to Gallery. */
typedef struct {
    uint8_t *pixels;
    size_t bytes;
    uint32_t width, height, original_width, original_height;
    uint8_t *gray;
    int gray_width, gray_height;
    bool png;
} gallery_image_t;

bool gallery_image_load(const char *path, uint32_t width, uint32_t height,
                        bool thumbnail, bool scan, gallery_image_t *out);
void gallery_image_free(gallery_image_t *image);
