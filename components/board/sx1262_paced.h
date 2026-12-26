/*
 * One short SX1262 command on every tick of a hardware timer -- private to the
 * board component (board_sx1262_fm.cpp).
 *
 * WHY NOT A TASK. The walkie needs the chip every 60-80 us. Through the SPI
 * driver, from a task, each command runs code and touches a stack in PSRAM,
 * which the display saturates: with the whole system up, commands took up to
 * 600 us and the voice broke up (measured on V1). Here the timer's interrupt
 * writes the command into the SPI peripheral's own buffer: its code and data
 * are in internal RAM, and nothing waits for the transfer.
 *
 * THE CALLER holds the radio (board_lora_lend.h) and its lock, and primes the
 * bus: one command of the same kind through the driver, which leaves the
 * peripheral set up for this chip, right before start and resume. The
 * interrupt runs on the core that calls sx1262_paced_start(), and so must the
 * rest be called. One user at a time.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SX1262_PACED_RING 2048          /* entries; a power of two */

typedef struct {
    uint32_t period_us;
    int busy_pin;
    bool send;                          /* SetRfFrequency; else GetRssiInst */
    uint32_t word;                      /* send: the frequency the values are added to */
} sx1262_paced_cfg_t;

typedef struct {
    uint32_t done;                      /* commands sent */
    uint32_t late;                      /* periods without one: a late interrupt, a busy chip */
    uint32_t starved;                   /* send: periods with an empty ring */
    uint32_t dry;                       /* ... since the last value */
    uint32_t dropped;                   /* read: readings that found the ring full */
} sx1262_paced_stats_t;

bool sx1262_paced_start(const sx1262_paced_cfg_t *cfg);
void sx1262_paced_stop(void);
void sx1262_paced_stats(sx1262_paced_stats_t *out);

/* To lend the bus for an instant: pause waits for a command to end, so nearly
 * a whole period is free, and leaves the peripheral idle. sx1262_paced_dirty()
 * says whether somebody else set it up since; then prime it again. Periods
 * that pass meanwhile are made up for: the pace is kept. */
void sx1262_paced_pause(void);
bool sx1262_paced_dirty(void);
void sx1262_paced_resume(void);

/* Send: a value of the ring goes out every period. False when it is full. */
bool sx1262_paced_put(int16_t value);
uint32_t sx1262_paced_queued(void);

/* Read: the oldest reading, as the chip gives it (-dBm * 2), and how many
 * periods passed since the one before. False when there is none. */
bool sx1262_paced_get(uint8_t *value, uint8_t *periods);

#ifdef __cplusplus
}
#endif
