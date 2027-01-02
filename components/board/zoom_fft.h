/*
 * The spectrum of a baseband stream for Espectro's zoom when the P4 makes it
 * (V1's SX1262: sx1262_band.h), in the units the LR2021's own FFT gives
 * (board_lora_fft.cpp): 256 bins in half decibels, lowest frequency first, the
 * centre at bin 128. Plain C, tested on the host (test/host/test_zoom_fft.c).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ZOOM_FFT_BINS 256
#define ZOOM_FFT_MAX  512
/* What a carrier of length 1 reads, in half decibels: the rest is under it. */
#define ZOOM_FFT_UNIT 120

typedef struct {
    float window[2][ZOOM_FFT_MAX];      /* Hann, for 256 and for 512 */
    float cosine[ZOOM_FFT_MAX / 2], sine[ZOOM_FFT_MAX / 2];
    float re[ZOOM_FFT_MAX], im[ZOOM_FFT_MAX];
} zoom_fft_t;

void zoom_fft_init(zoom_fft_t *z);
/* The whole of 256 interleaved I, Q pairs; or, `half`, the middle half of 512:
 * the same bins over half the span, twice as fine. */
void zoom_fft_run(zoom_fft_t *z, const int8_t *iq, bool half, uint8_t bins[ZOOM_FFT_BINS]);

#ifdef __cplusplus
}
#endif
