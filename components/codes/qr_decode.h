/* Turning a located symbol into text, internal to `codes`. */
#ifndef CODES_QR_DECODE_H
#define CODES_QR_DECODE_H

#include "codes.h"
#include "qr_detect.h"

/* False when the symbol cannot be read -- a bad format field, or damage past
 * what the check bytes can repair. Refusing is the point: text invented from a
 * broken symbol is worse than no text. */
bool qr_decode(qr_scan_t *w, const bin_t *b, const qr_symbol_t *sym, codes_result_t *out);

#endif
