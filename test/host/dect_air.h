/*
 * Invented DECT bases for the scanner's tests: what a receiver would sample
 * of them, written from the transmitter's side of the standard (EN 300 175-2
 * §4 and §5 for the radio, -3 §6 and §7 for the bits).
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* An A-field: header, 40 bits of tail and the check bits worked out by long
 * division, not as the receiver does. */
void air_a_field(int tail_kind, uint64_t tail, uint8_t a[8]);
/* Q tails, by the bits' numbers in the standard. */
uint64_t air_system(int slot, int carrier, uint32_t carriers_9_to_0);
uint64_t air_abilities(uint32_t higher_layer_a32_to_a47);
uint64_t air_multiframe(uint32_t number);

/* Adds a slot to n samples at `rate`: S-field, A-field and 324 bits of
 * anything, the S-field starting `at` samples in (any fraction, also before
 * the first), hz off the centre. A handset's has the opposite S-field. */
void air_slot(float *iq, int n, double rate, double at, double hz, double gain, bool handset,
    const uint8_t a[8]);
