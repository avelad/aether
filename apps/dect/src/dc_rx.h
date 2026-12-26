/*
 * Finds what DECT bases send in a burst of samples: the S-field that opens
 * every slot, and the 64 bits of the A-field after it. Handsets open theirs
 * with the opposite bits and are left out: a handset on the air says that
 * somebody is on the phone.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define DC_BURST    16384
#define DC_CARRIERS 10
#define DC_A_BYTES  8
/* The S-field and the A-field, in bits, and the bits in a second. */
#define DC_BITS     96
#define DC_BIT_RATE 1152000

/* The carriers go down from 1897.344 MHz. */
static inline uint32_t dc_khz(int carrier)
{
    return 1897344u - 1728u * (uint32_t)carrier;
}

typedef struct {
    int carrier;
    float at;     /* the sample where the S-field starts */
    float hz;     /* how far from the carrier it is */
    float level;  /* dB from the converter's full scale */
    uint8_t a[DC_A_BYTES];
} dc_frame_t;

/* What it learns of the noise from burst to burst: all zeros to begin with,
 * and again when the rate or the gain is another. */
typedef struct {
    float floor[DC_CARRIERS];
} dc_rx_t;

#define DC_QUIET (-200.0f) /* a carrier that the burst does not cover */

/* The frames of a burst of DC_BURST samples whose R-CRC is right, `max` at
 * most, and the strongest that each carrier was for the length of an A-field. */
int dc_receive(dc_rx_t *rx, const int16_t *iq, uint32_t centre_khz, uint32_t rate, dc_frame_t *out,
    int max, float level[DC_CARRIERS]);

/* The check bits of an A-field's first 48 (EN 300 175-3 §6.2.5.2). */
uint16_t dc_crc(const uint8_t a[DC_A_BYTES]);
