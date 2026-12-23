/* The radio's turns: lw_turn.h. */
#include "lw_turn.h"

const uint32_t LW_FREQ_UP[3] = {868100000u, 868300000u, 868500000u};

/* Four spreading factors, from `sf` up. */
#define FOUR_FROM(sf) ((uint16_t)(0xFu << (sf)))

lw_turn_t lw_turn(lw_hear_t hear, int sf_count, unsigned n)
{
    const bool four = sf_count >= 4;
    lw_turn_t t = {.up = hear == LW_HEAR_UP, .freq_hz = LW_FREQ_DOWN};
    if (hear == LW_HEAR_BOTH) {
        t.up = n % 2;
        n /= 2;
    }
    if (!t.up) {
        /* Networks pick one spreading factor for the window: SF12 is the
         * standard's and SF9 The Things Network's. */
        const uint16_t one = n % 2 ? 1u << 9 : 1u << 12;
        t.sfs = four ? FOUR_FROM(9) : one;
    } else if (four) {
        /* Round the three channels low, then round again high. */
        t.freq_hz = LW_FREQ_UP[n % 3];
        t.sfs = FOUR_FROM(n / 3 % 2 ? 9 : 7);
    } else {
        /* All eighteen pairs: the channel slips one every six turns. */
        t.freq_hz = LW_FREQ_UP[(n + n / 6) % 3];
        t.sfs = (uint16_t)(1u << (7 + n % 6));
    }
    return t;
}
