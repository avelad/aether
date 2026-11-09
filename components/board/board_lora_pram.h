/* The LR2021's Patch RAM: loading a program for its own CPU and the commands
 * that talk to it. Shared by the on-chip FFT (board_lora_fft.cpp) and the
 * sub-GHz program (board_lora_subghz.cpp). The chip holds one program at a
 * time and a reset clears it.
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
