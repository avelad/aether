/* JPEG 2000 still images (a raw codestream or a JP2 file) to RGB565. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Decodes `data` into a malloc'd RGB565 buffer the caller frees. The finest
 * wavelet levels are skipped while the result stays at least min_width x
 * min_height, which is most of the work saved for a thumbnail. Greyscale,
 * RGB and sYCC images are accepted, with any component subsampling. */
bool img_j2k_decode_rgb565(const uint8_t *data, size_t size, uint32_t min_width, uint32_t min_height,
    uint8_t **pixels, size_t *bytes, uint32_t *width, uint32_t *height);

/* True when `data` starts like a JP2 file or a J2K codestream. */
bool img_j2k_detect(const uint8_t *data, size_t size);

#ifdef __cplusplus
}
#endif
