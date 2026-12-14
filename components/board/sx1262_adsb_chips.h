/*
 * A Mode S word, written as the chips the LR2021's OOK engine would have
 * produced: 13 chips of silence, then "10" for a 1 and "01" for a 0. This is
 * how V1's SX1262 receiver (board_sx1262_adsb.cpp) hands its decoded words to
 * the same sink, and adsb_from_chips() checks them again on the way in.
 * Plain C, so the host test (test/host/run_sx1262_adsb.sh) builds it as is.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define SX1262_ADSB_CHIP_BYTES 30 /* the LR2021's packet: 240 chips */
#define SX1262_ADSB_FIRST_CHIP 13 /* svc_adsb tries this offset first */

/* `len` is 7 or 14 bytes; false for anything else. */
static inline bool sx1262_adsb_chips(const uint8_t *word, size_t len, uint8_t chips[SX1262_ADSB_CHIP_BYTES])
{
    if (len != 7 && len != 14) {
        return false;
    }
    memset(chips, 0, SX1262_ADSB_CHIP_BYTES);
    for (size_t b = 0; b < len * 8; b++) {
        const int bit = (word[b >> 3] >> (7 - (b & 7))) & 1;
        const size_t c = SX1262_ADSB_FIRST_CHIP + 2 * b + (bit ? 0 : 1);
        chips[c >> 3] |= (uint8_t)(0x80u >> (c & 7));
    }
    return true;
}
