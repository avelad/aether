/*
 * The manufacturers' own layouts (wm_frame.h's wm_layout_t), read the way
 * wmbusmeters' drivers read them: drivers/src/<driver>.xmq, and for Diehl's
 * PRIOS and Qundis's encrypted walk-by data set src/manufacturer_specificities.cc.
 * Private to wm_frame.c.
 */
#pragma once

#include "wm_frame.h"

/* Whether the layout reads the frame itself, in place of the TPL's security
 * and the record walk: its data is not in records, or not encrypted the
 * EN 13757-7 way. */
bool wm_layout_own(wm_layout_t l);

/* Decodes the layout into f->rec[] and f->status. frame and n: the frame as
 * wm_frame_parse got it (from C); key: the meter's, or NULL. For a layout
 * that is not its own, after the record walk. */
void wm_layout_decode(wm_frame_t *f, wm_layout_t l, const uint8_t *frame, size_t n, const uint8_t *key);

/* Diehl's PRIOS frames, and its scrambled OMS ones: the meter's own number
 * and type, where the link layer carries them in another order (manufacturer_specificities.cc,
 * transformDiehlAddress). Sets f->addr_own when it applies. */
void wm_layout_diehl_address(wm_frame_t *f);

/* Diehl's scrambled OMS frames (CI 7A, a security mode of 16 or more):
 * unscrambles the data after the TPL header in f->data[] and sets f->sec.
 * False when neither the key nor the maker's opens it. */
bool wm_layout_diehl_open(wm_frame_t *f, const uint8_t *frame, size_t n, const uint8_t *key);

/* The AES key Diehl's meters leave the factory with, NULL for another
 * maker's. */
const uint8_t *wm_layout_diehl_aes(const wm_frame_t *f);
