/*
 * The LR2021's raw baseband as a stream that runs beside the whole system: the
 * radio's side of broadcast FM (os_fm.h) and of os_rf.h's IQ.
 *
 * 250,000 complex samples a second of one signed byte each for I and Q, through
 * a 250 kHz filter: flat over about 100 kHz either side. docs/apps/FM.md §2 has
 * the measurements behind it. Borrows Meshtastic's radio for as long as it
 * runs, and there is one at a time.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BOARD_IQ_RATE_HZ 250000u
/* The most one call of the sink carries. */
#define BOARD_IQ_BLOCK_MAX 1280u
#define BOARD_IQ_GAIN_MAX 13u

/* An LR2021 that this build can stream from. */
bool board_iq_available(void);
/* The same and an Aether audio path: what broadcast FM needs. */
bool board_fm_available(void);

typedef enum {
    BOARD_IQ_OFF = 0,
    BOARD_IQ_STARTING, /* waiting for the radio, or setting it up */
    BOARD_IQ_RUNNING,
    BOARD_IQ_FAILED,   /* it gave up and handed the radio back; stop, then start again */
} board_iq_state_t;

/* Interleaved I, Q received at `hz`. `first`: it does not follow the block
 * before it (a new frequency, or a gap). Runs on the receiving task, which
 * has 2 ms between FIFO reads: copy and leave, never block. */
typedef void (*board_iq_sink)(const int8_t *iq, size_t bytes, uint32_t hz, bool first, void *ctx);

/* `gain`: the chip's fixed step, 1..BOARD_IQ_GAIN_MAX, or 0 for its own AGC,
 * which moves in the middle of the stream. False when something else has the
 * radio. */
bool board_iq_start(uint32_t hz, uint8_t gain, board_iq_sink sink, void *ctx);
/* Another frequency, taken up within about 100 ms: `first` marks it. */
void board_iq_tune(uint32_t hz);
/* Waits for the task to give the radio back. */
void board_iq_stop(void);
board_iq_state_t board_iq_state(void);
/* The signal's strength in the filter, dBm, read every 10 ms: the samples do
 * not carry it, their gain follows it whatever the step. -127 before the first. */
float board_iq_rssi(void);
/* Another period for the stream that runs; board_iq_start() puts it back to
 * 10 ms. Each reading takes the bus some 50 us. */
void board_iq_rssi_period(uint32_t us);
/* Streams that ended early and were set up again: each is a gap. */
uint32_t board_iq_restarts(void);

#ifdef __cplusplus
}
#endif
