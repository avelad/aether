/*
 * A DroneID frame in one burst of the co-processor's samples (os_rf.h IQ,
 * 16 MS/s): found by its two reference symbols, then turned into soft bits.
 * Written from the published description of the waveform
 * (docs/apps/DRONES.md). Static buffers: one task.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "dr_code.h"

#define DR_RATE  16000000
#define DR_BURST 16384 /* samples: 1.024 ms, and a frame is 0.572 */
/* From the first reference's start to that of the frame, and the frame's
 * length, in samples. */
#define DR_REF_AT 2367
#define DR_FRAME  9150

typedef struct {
    float first, second; /* how well each reference matches, 0..1 */
    int32_t at;          /* where the first one starts */
    float hz;            /* how far the frame is off our frequency */
} dr_found_t;

/* The best place for a frame, whether there is one or not. */
void dr_find(const int16_t *iq, dr_found_t *f);
/* Both references are there. Noise reaches 0.02, Wi-Fi only ever the first:
 * the second is looked for only then. */
bool dr_is_frame(const dr_found_t *f);

/* The soft bits of the frame at f. Symbols the burst cut off are zeros.
 * Returns false if a reference is among them. */
bool dr_demod(const int16_t *iq, const dr_found_t *f, float soft[DR_SOFT], float *snr_db);
