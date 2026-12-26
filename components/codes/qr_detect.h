/* Locating a symbol in an image, internal to `codes`. */
#ifndef CODES_QR_DETECT_H
#define CODES_QR_DETECT_H

#include "bitmap.h"
#include "codes.h"

/* Module space (u,v) to image space, as eight coefficients of a homography.
 * Eight and not six because three finders give an affine map, and affine cannot
 * express a symbol photographed at an angle. */
typedef struct {
    float c[8];
} qr_transform_t;

/* A symbol mapped piecewise: one homography per cell of the lattice its
 * alignment patterns sit on, each from four points measured around that cell.
 * pos[] are the lattice lines in module space (pattern centres). At most four
 * per axis up to version 20, so at most three cells per axis. */
typedef struct {
    int n;
    float pos[4];
    qr_transform_t cell[3][3];
} qr_grid_t;

typedef struct {
    qr_transform_t t;
    int size;        /* modules per side */
    float module;      /* pixels per module, averaged over the finders */
    float cx[4], cy[4];/* corners in the image, clockwise from top-left */
    const qr_grid_t *grid;  /* NULL: `t` maps the whole symbol */
} qr_symbol_t;

/* One of the finder search's hits, and how many rows voted for it. */
typedef struct {
    float x, y, mod;
    int n;
} qr_cand_t;

#define QR_MAX_CAND   256
#define QR_MAX_BLOCKS 64
#define QR_MAX_CW     4096

/* Everything one scan works in, allocated by scan.c for as long as the scan
 * lasts. About 48 KB: too much for any task's stack, and not static because
 * scans can overlap -- the Camera's last one is still winding down when the
 * next opening or the Gallery starts its own. */
typedef struct {
    codes_stop_fn stop;
    void *stop_ctx;
    bool stopped;

    qr_cand_t cand[QR_MAX_CAND];                          /* qr_detect    */
    qr_grid_t grid;                                       /* qr_piecewise */
    uint8_t mod[CODES_MAX_MODULES * CODES_MAX_MODULES];   /* qr_decode, from here on */
    uint8_t fn[CODES_MAX_MODULES * CODES_MAX_MODULES];
    uint8_t cw[QR_MAX_CW];
    uint8_t data[QR_MAX_CW];
    uint8_t blk[QR_MAX_BLOCKS][256];
    int dlen[QR_MAX_BLOCKS];
} qr_scan_t;

/* Give the core back, then ask whether to carry on. Once it has said stop it
 * keeps saying so without asking again. Every loop that can run for more than
 * a few tens of milliseconds goes through here. */
bool qr_stopped(qr_scan_t *s);

void qr_map(const qr_transform_t *t, float u, float v, float *x, float *y);

/* Module space to image space for this symbol: through its grid's cell when it
 * has one, through `t` otherwise. */
void qr_map_symbol(const qr_symbol_t *s, float u, float v, float *x, float *y);

/* Returns how many symbols were located, up to `max`. Locating is not decoding:
 * a hit here may still fail Reed-Solomon. */
int qr_detect(qr_scan_t *w, const bin_t *b, qr_symbol_t *out, int max);

/* Move the fourth corner -- the one with no finder under it -- to wherever it
 * makes the sampled grid crispest, and rebuild the transform. Costs a few
 * hundred grid samplings, so the scanner only calls it once the cheap grids
 * have already failed to decode. Returns false if the symbol is unusable or the
 * scan was stopped. */
bool qr_refine(qr_scan_t *w, const bin_t *b, qr_symbol_t *s);

/* Find every alignment pattern near where `s->t` predicts it and give the
 * symbol a piecewise grid built on them (s->grid, which is the scan's one
 * grid: good until the next call). For a big symbol under a keystone, where one
 * homography from four points cannot place 65 modules to within a pixel.
 * False when the version has no interior pattern, none was found, or the scan
 * was stopped. */
bool qr_piecewise(qr_scan_t *w, const bin_t *b, qr_symbol_t *s);

#endif
