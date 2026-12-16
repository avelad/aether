/*
 * From a burst of baseband samples to power per step of a sweep.
 *
 * Pure arithmetic, no radio and no RTOS, so the host tests run it against
 * answers worked out from the signal they feed in (test/host/test_sdr_dsp.c).
 *
 * THE UNIT IS dBFS: 0 dBFS is a complex carrier at the converter's full scale
 * (511 on either side). It is not dBm -- the receiver's gain sits in front of
 * the converter and its index is not a calibrated number of decibels -- so a
 * screen that shows these says dBFS.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SDR_DSP_NFFT 2048u

/* Power per FFT bin, lowest frequency first (bin SDR_DSP_NFFT/2 is the
 * centre), in full-scale units: a full-scale carrier on a bin sums to 1.0
 * over the bins its window spreads it across.
 *
 * `iq` is I0 Q0 I1 Q1... as the co-processor delivered them; `mirrored` says
 * the receiver hands the spectrum over upside down (the C6 does) and is undone
 * here. The mean is removed first -- the converter's offset is a carrier at
 * the centre otherwise -- and overlapping Hann-windowed transforms are
 * averaged across the whole burst. False when there are fewer samples than
 * one transform. */
bool sdr_dsp_psd(const int16_t *iq, size_t samples, bool mirrored, float *psd);

/* The bins of one burst, folded onto the steps of a sweep.
 *
 * Each step `freq_hz[i]` stands for the stretch halfway to its neighbours.
 * Steps whose stretch lies inside `centre_hz` ± `usable_hz` get the summed
 * power of the bins in it, in dBFS; the bins within `notch_hz` of the centre
 * are left out and the rest scaled up for them, and a step that has no bin of
 * its own outside the notch takes the bin nearest its frequency. Steps outside
 * the usable stretch are left as they are, so several bursts fill one sweep.
 * `filled[i]` is set for every step written. */
void sdr_dsp_steps(const float *psd, double rate_hz, double centre_hz, double usable_hz, double notch_hz,
    const uint32_t *freq_hz, uint16_t n, float *db, bool *filled);

/* In-place radix-2 transform, n a power of two up to 4096. `re`/`im` hold the
 * signal on entry and its spectrum, bin 0 first, on return. */
void sdr_dsp_fft(float *re, float *im, unsigned n);

#ifdef __cplusplus
}
#endif
