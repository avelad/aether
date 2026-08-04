/* GF(256) and Reed-Solomon, internal to `codes`. Not in include/ because
 * nothing outside the component should be doing field arithmetic. */
#ifndef CODES_GF256_H
#define CODES_GF256_H

#include <stdbool.h>
#include <stdint.h>

/* The most check bytes any QR block uses is 30. Data Matrix goes higher; raise
 * this when it arrives rather than guessing now. */
#define GF_RS_MAX 32

void    gf_init(void);
uint8_t gf_mul(uint8_t a, uint8_t b);
uint8_t gf_exp(unsigned e);

void gf_rs_divisor(int n, uint8_t *out);
void gf_rs_encode(const uint8_t *data, int len, int n, uint8_t *out);

/* Repair a codeword in place: `total` bytes of which the last `n` are check
 * bytes. Corrects up to n/2 wrong bytes wherever they are, which is the whole
 * reason a photograph of a symbol works at all.
 *
 * Returns false when there are more errors than the check bytes can locate --
 * the important case, because it is what stops a misread from being handed
 * upward as if it were text. */
bool gf_rs_decode(uint8_t *data, int total, int n);

#endif
