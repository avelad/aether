/*
 * The LR2021 as a broadcast FM receiver, 87.5-108 MHz -- the radio's side of
 * os_fm.h. docs/apps/FM.md has the measurements behind it.
 *
 * Raw baseband, 250,000 complex samples a second of one signed byte each for I
 * and Q, through a 250 kHz filter wide enough for a whole station. The P4
 * demodulates it (os_fm). Borrows Meshtastic's radio for as long as it runs.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BOARD_FM_RATE_HZ 250000u
/* The most one call of the sink carries. */
#define BOARD_FM_BLOCK_MAX 1280u

/* An LR2021 and an Aether audio path. */
bool board_fm_available(void);

typedef enum {
    BOARD_FM_OFF = 0,
    BOARD_FM_STARTING, /* waiting for the radio, or setting it up */
    BOARD_FM_RUNNING,
    BOARD_FM_FAILED,   /* it gave up and handed the radio back; stop, then start again */
} board_fm_state_t;

/* Interleaved I, Q received at `hz`. `first`: it does not follow the block
 * before it (a new frequency, or a gap). Runs on the receiving task, which
 * has 2 ms between FIFO reads: copy and leave, never block. */
typedef void (*board_fm_sink)(const int8_t *iq, size_t bytes, uint32_t hz, bool first, void *ctx);

bool board_fm_start(uint32_t hz, board_fm_sink sink, void *ctx);
/* Another frequency, taken up within about 100 ms: `first` marks it. */
void board_fm_tune(uint32_t hz);
/* Waits for the task to give the radio back. */
void board_fm_stop(void);
board_fm_state_t board_fm_state(void);
/* Streams that ended early and were set up again: each is a gap in the sound. */
uint32_t board_fm_restarts(void);

#ifdef __cplusplus
}
#endif
