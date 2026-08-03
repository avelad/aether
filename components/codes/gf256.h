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

#endif
