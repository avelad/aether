/* The ADS-B filter the LR2021's CPU runs on every packet its OOK engine hands
 * over (radio.c, entry 6), on its own so the host tests build the same code
 * (test/host/test_adsb_chip.c).
 *
 * The chip cannot know which aircraft the P4 has heard, so it does not decide
 * what a frame is: it drops what components/adsb's adsb_from_chips() would
 * refuse whatever addresses it knows. That is, a packet passes when at some
 * chip offset the chips read as Mode S PPM with at most two ambiguous bits
 * and some reading of those is a frame the decoder accepts by its own parity
 * (DF17/18 with a zero CRC, DF11 with a zero CRC above the interrogator code)
 * or could accept by address (DF0/4/5/16/20/21 with a nonzero CRC). Everything
 * adsb_from_chips() can accept passes, so the P4 decodes exactly what it did.
 *
 * Noise is what the detector mostly hands over (600-1250 packets a second at
 * 1090 MHz), so the reject comes first and cheaply: a running count of
 * ambiguous chip pairs (00 or 11) on both pair grids, and an offset with more
 * than two in its first 56 bits is gone in two loads -- the decoder gives up on
 * it too. Integer only and no library calls: there is no libgcc in the image.
 */
#ifndef ADSB_CHIP_H
#define ADSB_CHIP_H

#include <stdint.h>

#ifndef ADSB_FN
#define ADSB_FN static inline
#endif

#define ADSB_CHIP_BYTES 30                  /* the packet: 240 chips, a long frame is 224 */

ADSB_FN uint32_t adsb_chip_bit(const uint8_t *c, uint32_t i)
{
    return (c[i >> 3] >> (7 - (i & 7))) & 1u;
}

/* adsb_crc(): the Mode S parity over `nbits` bits, MSB first. */
ADSB_FN uint32_t adsb_chip_crc(const uint8_t *m, uint32_t nbits)
{
    uint32_t r = 0;
    for (uint32_t i = 0; i < nbits; i++) {
        r = (r << 1) | ((m[i >> 3] >> (7 - (i & 7))) & 1u);
        if (r & 0x1000000u) {
            r ^= 0x1FFF409u;
        }
    }
    return r & 0xFFFFFFu;
}

/* accept() in components/adsb/adsb.c with every address known. */
ADSB_FN int adsb_chip_could_accept(const uint8_t *m, uint32_t nbits)
{
    const uint32_t df = m[0] >> 3, r = adsb_chip_crc(m, nbits);
    switch (df) {
    case 17:
    case 18:
        return r == 0;
    case 11:
        return (r & ~0x7Fu) == 0;
    case 0:
    case 4:
    case 5:
    case 16:
    case 20:
    case 21:
        return r != 0;
    default:
        return 0;
    }
}

/* adsb_from_chips() at one offset, the frame read the way it reads it. */
ADSB_FN int adsb_chip_offset(const uint8_t *c, uint32_t nchips, uint32_t off)
{
    uint8_t f[14];
    for (int i = 0; i < 14; i++) {
        f[i] = 0;
    }
    uint32_t amb[2], namb = 0;
    uint32_t maxbits = (nchips - off) / 2;
    if (maxbits > 112) {
        maxbits = 112;
    }
    uint32_t want = 56;
    for (uint32_t i = 0; i < want && i < maxbits; i++) {
        const uint32_t a = adsb_chip_bit(c, off + 2 * i), b = adsb_chip_bit(c, off + 2 * i + 1);
        if (a == b) {
            if (namb == 2) {
                return 0;
            }
            amb[namb++] = i;
        } else if (a) {
            f[i >> 3] |= (uint8_t)(0x80u >> (i & 7));
        }
        if (i == 4) {
            want = (f[0] >> 3) >= 16 ? 112 : 56;
            if (want > maxbits) {
                return 0;
            }
        }
    }
    for (uint32_t combo = 0; combo < (1u << namb); combo++) {
        uint8_t g[14];
        for (int i = 0; i < 14; i++) {
            g[i] = f[i];
        }
        for (uint32_t j = 0; j < namb; j++) {
            if (combo & (1u << j)) {
                g[amb[j] >> 3] |= (uint8_t)(0x80u >> (amb[j] & 7));
            }
        }
        if (((g[0] >> 3) >= 16 ? 112u : 56u) != want) {
            continue;
        }
        if (adsb_chip_could_accept(g, want)) {
            return 1;
        }
    }
    return 0;
}

/* Does the packet hold a frame the P4 could accept? */
ADSB_FN int adsb_chip_plausible(const uint8_t *c)
{
    const uint32_t nchips = ADSB_CHIP_BYTES * 8, npairs = nchips / 2;
    /* p[g][j]: ambiguous pairs among the first j of grid g (pairs start at
     * chip 2k + g). */
    uint8_t p[2][ADSB_CHIP_BYTES * 4 + 1];
    for (uint32_t g = 0; g < 2; g++) {
        uint32_t n = 0;
        p[g][0] = 0;
        for (uint32_t j = 0; j < npairs; j++) {
            const uint32_t i = 2 * j + g;
            if (i + 1 < nchips && adsb_chip_bit(c, i) == adsb_chip_bit(c, i + 1)) {
                n++;
            }
            p[g][j + 1] = (uint8_t)n;
        }
    }
    for (uint32_t off = 0; off + 112 <= nchips; off++) {
        const uint32_t g = off & 1, s = off >> 1;
        if ((uint32_t)(p[g][s + 56] - p[g][s]) > 2) {
            continue;
        }
        if (adsb_chip_offset(c, nchips, off)) {
            return 1;
        }
    }
    return 0;
}

#endif
