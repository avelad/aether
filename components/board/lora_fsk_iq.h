/*
 * A Sub-GHz pulse list as 2-FSK baseband for the LR2021's I/Q transmitter --
 * private to the board component, pure C so test/host checks it.
 *
 * The CC1101 sends an FSK preset's pulse list by keying its modulator: a
 * positive run (signed microseconds, the list board_subghz_transmit takes) is
 * the carrier plus the deviation, a negative run the carrier minus it. The
 * LR2021 has no such input; its ROM 1.24 transmit path (lr2021_iq_tx, command
 * 0x0293) plays signed I8/Q8 pairs instead. This writes those pairs: a
 * constant-amplitude phasor that turns at +dev or -dev for as long as each run
 * lasts, continuous in phase, with each run's end rounded on the absolute time
 * so the rounding never accumulates.
 *
 * A burst holds at most LR2021_IQ_TX_MAX_SAMPLES pairs, so a long list goes
 * out as several. Each ends on a run boundary when it can (a single run longer
 * than a burst is split), and the cursor carries the position from one call to
 * the next. Every burst ends with LORA_FSK_IQ_TAIL_PAIRS more pairs at its
 * last run's tone: the transmitter cuts the end of a burst, and lr2021-sdr
 * measured that a receiver loses the last bit without at least 8 of them
 * (250 kbit/s FSK from 500,000 pairs a second, its research/live-tx-rx).
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    size_t pulse;     /* the run being written */
    uint64_t start_us;  /* where that run starts, from the first */
    uint64_t done;      /* pairs of that run already written */
    uint32_t phase;     /* the phasor's angle, a full turn = 2^32 */
} lora_fsk_iq_cursor;

#define LORA_FSK_IQ_TAIL_PAIRS 8u

/* Pairs the whole list takes at rate_hz, without the bursts' tails. */
uint64_t lora_fsk_iq_pairs(const int32_t *pulses, size_t count, uint32_t rate_hz);

/* Writes up to max_pairs interleaved I, Q pairs into out (2 * max_pairs
 * bytes) from *cur on, |I + jQ| = radius: the list's pairs, then the tail.
 * Returns the pairs written: 0 once the list is done, or when max_pairs
 * leaves no room for a pair of the list besides the tail. */
size_t lora_fsk_iq_fill(const int32_t *pulses, size_t count, uint32_t rate_hz, uint32_t dev_hz, int radius,
    lora_fsk_iq_cursor *cur, int8_t *out, size_t max_pairs);

#ifdef __cplusplus
}
#endif
