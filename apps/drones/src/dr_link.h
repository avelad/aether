/*
 * The video link between a DJI drone and its remote (OcuSync) in one burst of
 * the co-processor's samples: that it is there, never what it says. It is
 * OFDM with Zadoff-Chu symbols among the others, whose root is not the same
 * in every link, so they are known by their shape (docs/apps/DRONES.md §3).
 * Static buffers: one task.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "dr_rx.h"

/* Nothing but the link passed .44, in some 8,000 bursts of a flat's 2.4 GHz. */
#define DR_LINK_MIN .6f

typedef struct {
    float likeness; /* the best symbol's to a Zadoff-Chu one, 0..1 */
    float root;     /* that one's, over its length */
    int carriers_khz; /* apart: 15 or 30, the link's two ways; 0: none */
    float level;    /* of the whole burst, rms */
    float peak;     /* of that symbol, or of the strongest stretch */
} dr_link_t;

/* `quiet`: the level of a burst with nothing in it, or 0. One that hardly
 * passes it is not looked into: no link that weak can be told. */
void dr_link_find(const int16_t *iq, float quiet, dr_link_t *l);
static inline bool dr_is_link(const dr_link_t *l)
{
    return l->likeness > DR_LINK_MIN;
}
