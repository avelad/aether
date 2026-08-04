/* Locating a symbol in an image, internal to `codes`. */
#ifndef CODES_QR_DETECT_H
#define CODES_QR_DETECT_H

#include "bitmap.h"
#include "codes.h"

/* Module space (u,v) to image space, as eight coefficients of a homography.
 * Eight and not six because three finders give an affine map, and affine cannot
 * express a symbol photographed at an angle. */
typedef struct { float c[8]; } qr_transform_t;

typedef struct {
    qr_transform_t t;
    int   size;        /* modules per side */
    float module;      /* pixels per module, averaged over the finders */
    float cx[4], cy[4];/* corners in the image, clockwise from top-left */
} qr_symbol_t;

void qr_map(const qr_transform_t *t, float u, float v, float *x, float *y);

/* Returns how many symbols were located, up to `max`. Locating is not decoding:
 * a hit here may still fail Reed-Solomon. */
int qr_detect(const bin_t *b, qr_symbol_t *out, int max);

#endif
