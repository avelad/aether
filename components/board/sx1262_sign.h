/*
 * An FM channel from the sign bits of V1's SX1262 (board_sx1262_fm.cpp), in
 * pure C so the host tests build the same code (test/host/test_sx1262_sign.c).
 *
 * THE INPUT. With register 0x0587 at 0xE4 the chip's FSK receiver puts a 16 MHz
 * clock on BUSY and, on MISO, the sign of I while that clock is high and of Q
 * while it is low. sx1262_sign_cap.h photographs both pins 20 times for each
 * sign: four photographs to a byte, the first in the low bits, MISO in the
 * even ones and BUSY in the odd ones.
 *
 * THE CHAIN. MISO follows BUSY's edge some nanoseconds late, so a photograph
 * taken right after one shows I as Q or Q as I. Five photographs are two turns
 * of the clock: the one two places on was taken 12.5 ns earlier in its turn,
 * and when it saw the other level the edge was in between and neither I nor Q
 * gets a vote. Counting them costs 4 dB of SINAD (V1, a carrier at -103 dBm).
 * The rest of the twenty vote for each sign. The chip is tuned
 * SX_SIGN_OFFSET from the channel, a sixteenth of the sign rate, and a mixer
 * takes that out: the limiter's harmonics stay off the channel. From there it
 * is the LR2021's own receiver (pram/fm_rx.h): channel filter, power and
 * discriminator, 15,625 samples a second in board_walkie.h's FM16 units.
 *
 * ONE BIT HAS NO LEVEL. The total power is constant, so what the channel holds
 * of it says how much of what came through the chip's filter was the carrier:
 * sx_sign_power(). A stronger signal inside that filter takes the channel with
 * it, which reads as the carrier being gone.
 *
 * GAPS. To read a register the pins go back to SPI for an instant. BUSY stops
 * being a clock then, which marks those photographs: the samples they reach
 * are drawn as a line between their neighbours, and the count is kept.
 *
 * The output was found by Jefferson Pimenta (sx1262-re). The vote and the
 * mixer follow SAMS0N1TE's SX1262-LS (sx1262_narrow.c), both MIT:
 *
 * Copyright (c) 2026 SAMS0N1TE
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "pram/fm_rx.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SX_SIGN_FILTER_HZ 58600                         /* the chip's receive filter */
#define SX_SIGN_RATE      125000                        /* I and Q signs a second behind it */
#define SX_SIGN_PHOTOS    (20 * SX_SIGN_RATE)           /* photographs a second */
#define SX_SIGN_OFFSET    (-SX_SIGN_RATE / 16)          /* Hz, the tuning from the channel */
#define SX_SIGN_BYTES     5                             /* input for one sign of I and of Q */
#define SX_SIGN_OUT       (8 * SX_SIGN_BYTES)           /* input bytes for one output sample */

typedef struct {
    uint32_t votes[256];        /* four photographs: BUSY's count, Q's and I's votes of the first two */
    uint8_t held;               /* the last byte: its votes need the next one */
    struct fm_rx fm;
    struct fm_ring ring;
    int16_t out[FM_RING_N];
    unsigned phase;             /* the mixer's, of 16 */
    int bad;                    /* channel samples a gap still reaches */
    int owed;                   /* output samples to draw over a gap */
    int16_t last;
} sx_sign_t;

void sx_sign_init(sx_sign_t *s);
/* `bytes` of photographs, a multiple of SX_SIGN_OUT. Writes about
 * bytes / SX_SIGN_OUT samples to `audio` (up to `max`), returns how many: a gap
 * holds its own back until it ends. */
size_t sx_sign_block(sx_sign_t *s, const uint8_t *photos, size_t bytes, int16_t *audio, size_t max);
/* The channel's share of the whole power since the last call, 0 to 1: a clean
 * carrier is near 1. Negative with nothing measured. */
float sx_sign_power(sx_sign_t *s);

#ifdef __cplusplus
}
#endif
