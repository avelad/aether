/* The OOK slicer the LR2021's CPU runs (radio.c), on its own so the host
 * tests build the same code (test/host/test_lora_ook_slicer.c).
 *
 * The same slicer as board_subghz.cpp's on the P4, in integers: power summed
 * over three samples (24 us at 125 kS/s), a floor learned from the first
 * 4096 samples and then followed by the quiet ones, on at 10x the floor and
 * off below 5x (hysteresis), and a quiet stretch of 2500 samples (20 ms) sent
 * as a run of its own, which ends the frame for the decoders.
 *
 * Integer only and no library calls: there is no libgcc in the chip's image. */
#ifndef OOK_SLICER_H
#define OOK_SLICER_H

#include <stdint.h>

#define OOK_INIT_SAMPLES 4096u
#define OOK_FRAME_END    2500u
#define OOK_RING_N       256u           /* a power of two */

struct ook_slicer {
    uint32_t sh;                        /* power is (I^2 + Q^2) >> sh */
    uint32_t ninit, acc;                /* the floor's first estimate */
    uint32_t f8;                        /* the floor of a 3-sample sum, Q8 */
    int32_t frem;                       /* what the floor's slow update has not applied yet */
    uint32_t p1, p2, lvl, run, peak;
};

/* Runs out: bit 15 the level, bits 0-14 the length in samples. The reader owns
 * `tail`; a run that finds the ring full is counted in `drops`. */
struct ook_ring {
    volatile uint16_t *buf;             /* OOK_RING_N entries */
    uint32_t head, tail, drops, runs;
};

static inline void ook_emit(struct ook_ring *r, uint32_t lvl, uint32_t n)
{
    while (n) {
        uint32_t m = n > 0x7FFFu ? 0x7FFFu : n;
        n -= m;
        if (r->head - r->tail >= OOK_RING_N) {
            r->drops++;
            continue;
        }
        r->buf[r->head & (OOK_RING_N - 1)] = (uint16_t)((lvl << 15) | m);
        r->head++;
        r->runs++;
    }
}

/* `pairs` interleaved int16 I, Q samples. */
static inline void ook_slice(struct ook_slicer *s, struct ook_ring *r, const int16_t *b, uint32_t pairs)
{
    uint32_t sh = s->sh, p1 = s->p1, p2 = s->p2, f8 = s->f8, lvl = s->lvl, run = s->run;
    int32_t frem = s->frem;
    for (uint32_t i = 0; i < pairs; i++) {
        int32_t I = b[2 * i], Q = b[2 * i + 1];
        uint32_t p = ((uint32_t)(I * I) + (uint32_t)(Q * Q)) >> sh;
        uint32_t sum = p + p1 + p2;
        p2 = p1;
        p1 = p;
        if (sum > s->peak) {
            s->peak = sum;
        }
        if (s->ninit < OOK_INIT_SAMPLES) {
            uint32_t a = s->acc + sum;
            s->acc = a < s->acc ? 0xFFFFFFFFu : a;
            if (++s->ninit == OOK_INIT_SAMPLES) {
                f8 = s->acc >> 4;               /* the mean (acc / 4096) in Q8 */
                if (f8 > (1u << 28)) {
                    f8 = 1u << 28;
                }
                if (!f8) {
                    f8 = 1;
                }
            }
            continue;
        }
        uint32_t s8 = sum >= (1u << 24) ? 0xFFFFFFFFu : sum << 8;
        uint32_t nl = lvl ? s8 > f8 * 5u : s8 > f8 * 10u;
        /* The floor only follows quiet samples, by 1/8192 of the difference,
         * so the signal waited for cannot raise it. */
        if (!nl && s8 < f8 * 3u) {
            int32_t t = (int32_t)s8 - (int32_t)f8 + frem;
            int32_t q = t >> 13;
            frem = (int32_t)((uint32_t)t & 0x1FFFu);   /* t - q * 8192: q is floor(t / 8192) */
            f8 = (uint32_t)((int32_t)f8 + q);
            if (!f8) {
                f8 = 1;
            }
        }
        if (nl == lvl) {
            run++;
            if (!lvl && run >= OOK_FRAME_END) {
                ook_emit(r, 0, run);
                run = 0;
            }
            continue;
        }
        if (run) {
            ook_emit(r, lvl, run);
        }
        lvl = nl;
        run = 1;
    }
    s->p1 = p1;
    s->p2 = p2;
    s->f8 = f8;
    s->lvl = lvl;
    s->run = run;
    s->frem = frem;
}

#endif
