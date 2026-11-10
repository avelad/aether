/* The LR2021's Patch RAM: loading a program for its own CPU and the commands
 * that talk to it. Shared by the on-chip FFT (board_lora_fft.cpp) and our own
 * program, components/board/pram/radio.c (board_lora_subghz.cpp,
 * board_lora_fm.cpp). The chip holds one program at a time and a reset
 * clears it.
 *
 * Every call drives the borrowed LR2021 (board_lora_lend_chip()): the caller
 * holds the loan and the radio bus. Errors are lr2021_iq.h's codes, 0 = done. */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* A command and its status. */
int lr_pram_put(uint16_t op, const uint8_t *args, size_t n);

/* A command (at most 30 bytes of arguments) and `m` bytes of its answer. */
int lr_pram_get(uint16_t op, const uint8_t *args, size_t n, uint8_t *out, size_t m);

/* ReadRegMem32: `count` words (up to 32) as the chip's CPU sees them. */
int lr_pram_read(uint32_t addr, uint32_t *words, unsigned count);

/* WriteRegMem32: `count` words (up to 32) from `addr` on. */
int lr_pram_write(uint32_t addr, const uint32_t *words, unsigned count);

/* WriteRegMem32Mask with every bit: one word. */
int lr_pram_write1(uint32_t addr, uint32_t value);

/* Sub-command 2 answers `magic` (4 bytes): that program is active. */
bool lr_pram_hello(const char *magic);

/* From standby: write `blob` (little-endian words, as the CPU reads them),
 * activate it, read it back through the CPU's view and check it answers
 * `magic`. ~100 ms for 3 KB on V1. */
int lr_pram_load(const uint8_t *blob, size_t len, const char *magic);

/* Call sub-command `entry` with `n` bytes of parameters (at most 29) and
 * read `m` bytes of its answer. */
int lr_pram_call(uint8_t entry, const uint8_t *params, size_t n, uint8_t *out, size_t m);

/* Entries [tail, head) of a ring of `size` 16-bit entries (a power of two) at
 * `base`, into `out`: at most 64 a read. */
int lr_pram_ring16_read(uint32_t base, unsigned size, uint32_t tail, uint32_t head, uint16_t *out);

/* --- our program (pram/radio.c) ------------------------------------------- */

/* A program left by another borrower (ours or the FFT's) reset away: front-end
 * calibration with one active wedges the chip, so this comes before any. */
int lr_radio_clear(void);

/* Load it, from standby; it answers "AER1". */
int lr_radio_load(void);

/* It is the active program. */
bool lr_radio_active(void);

/* The receive set-up both of its receivers start from: board_lora_iq's
 * configuration at `hz` (LoRa SF7 at 31.25 kHz: source 2 at 125 kS/s, gain
 * step G10), the program, the stream routed into the FIFO, and receive. The
 * caller then starts its receiver's entry. */
int lr_radio_rx_setup(uint32_t hz);
