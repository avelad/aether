/* Which channel and spreading factors the radio takes at each turn. Pure,
 * for host tests (test/host/test_lorawan.c). */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Europe's second receive window (RP002, EU863-870), where networks answer. */
#define LW_FREQ_DOWN 869525000u
/* The three channels every device has from the start. */
extern const uint32_t LW_FREQ_UP[3];

typedef enum { LW_HEAR_DOWN, LW_HEAR_UP, LW_HEAR_BOTH, LW_HEAR_COUNT } lw_hear_t;

typedef struct {
    bool up;          /* devices; false: networks, whose polarity is inverted */
    uint32_t freq_hz;
    uint16_t sfs;     /* 1 << SF for each */
} lw_turn_t;

/* The turn number n, for a radio that hears `sf_count` spreading factors at
 * once: four, or one at a time. */
lw_turn_t lw_turn(lw_hear_t hear, int sf_count, unsigned n);
