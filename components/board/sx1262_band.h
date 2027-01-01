/*
 * 250,000 complex samples a second from the sign bits of V1's SX1262, in pure C
 * so the host tests build the same code (test/host/test_sx1262_band.c): the
 * stream board_iq.h has on the LR2021, for the FSK slicer and the zoom.
 * sx1262_sign.h says what the pins carry, and is the walkie's narrow channel.
 *
 * THE INPUT. Behind the 467 kHz filter the chip gives a million signs of I and
 * of Q a second. sx1262_sign_cap.h photographs the pins ten times for each,
 * 10 million a second: eight turns of the 16 MHz clock in five photographs, and
 * the one two places back was taken 12.5 ns earlier in its turn. When it saw
 * the other level of BUSY, MISO may still be the other sign, so that photograph
 * does not vote.
 *
 * THE OFFSET. A limiter turns a carrier at f into one at f with others at -3f,
 * 5f and -7f, 10, 14 and 17 dB under it. So the chip is tuned 125 kHz below the
 * channel: for a carrier within 50 kHz of the centre the first two fall outside
 * the window, and only the third can come back into it.
 *
 * ONE BIT HAS NO LEVEL. The whole power is constant: a strong signal anywhere in
 * the 467 kHz pushes everything else down.
 *
 * GAPS. While a register is read BUSY is no clock: sx_band_block() says so, and
 * what it made of that block is to be thrown away.
 *
 * THE ARITHMETIC. Four signs in, one pair out, and the mixer's turn repeats every
 * eight: the filter is a sum of 24 table entries, for both halves of the pair at
 * once.
 *
 * The output was found by Jefferson Pimenta (sx1262-re); receiving behind this
 * filter with an offset follows SAMS0N1TE's SX1262-LS. Both MIT, the notice is
 * in sx1262_sign.h.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SX_BAND_RATE      250000                /* pairs a second out */
#define SX_BAND_PHOTOS    10000000              /* photographs a second */
#define SX_BAND_OFFSET    (-125000)             /* Hz, the tuning from the centre */
#define SX_BAND_BYTES     10                    /* input for one pair */
#define SX_BAND_PASS_HZ   100000                /* either side of the centre, flat within 1 dB */
#define SX_BAND_TAPS      48

#define SX_BAND_GROUPS    (SX_BAND_TAPS / 4)

typedef struct {
    uint16_t four[1024], two[64];               /* votes, by the photographs and BUSY before them */
    int32_t taps[SX_BAND_GROUPS][32];           /* four signs' share of a pair */
    uint8_t hist[2 * SX_BAND_GROUPS];           /* written twice, for contiguous reads */
    unsigned at;
    bool odd;
    unsigned high, i, q;                        /* the last two photographs' BUSY, the last signs */
} sx_band_t;

void sx_band_init(sx_band_t *s);
/* `bytes` of photographs, a multiple of 2 * SX_BAND_BYTES. Writes one I, Q
 * pair for every SX_BAND_BYTES; a clean carrier is about 90 long. False when
 * it was not a clock. */
bool sx_band_block(sx_band_t *s, const uint8_t *photos, size_t bytes, int8_t *iq);

#ifdef __cplusplus
}
#endif
