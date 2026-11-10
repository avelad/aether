/*
 * The LR2021 as a PMR446 walkie talkie radio -- the board's side of
 * docs/apps/WALKIE.md.
 *
 * Receive runs on the LR2021's own CPU (board_lora_fm.h): channel filter and
 * discriminator on the chip, 15.625 kS/s of demodulated audio to the P4. When
 * the chip's program cannot start, the raw I/Q stream (board_lora_iq.h) is
 * handed through instead, for the P4 to demodulate.
 * Transmit is a continuous GFSK packet whose bytes ARE the modulation: 100 kbps,
 * +-2.5 kHz, one bit per sigma-delta sample (the recipe proved against a real
 * walkie), refilled from the caller every millisecond.
 *
 * Both borrow Meshtastic's radio (board_lora_lend.h). Neither calls the other:
 * the caller sequences them, and board_walkie_transmit() stops a running
 * receive itself because only one of them can hold the chip.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* An LR2021 and an Aether audio path: V1's TFT SKU. */
bool board_walkie_available(void);

/* Meshtastic's frames are not heard while the app holds the radio. */
bool board_walkie_mesh_paused(void);

/* ---- receive ---- */

typedef enum {
    /* Interleaved little-endian int16 I,Q at 125,000 pairs a second
     * (walkie_rx_process). */
    BOARD_WALKIE_RX_IQ16 = 0,
    /* int16 discriminator output at 15,625 samples a second, 65536 per turn
     * per 31.25 kS/s sample (walkie_rx_process_fm), with the in-channel power
     * from board_walkie_rx_take_power(). */
    BOARD_WALKIE_RX_FM16 = 1,
} board_walkie_rx_format_t;

typedef void (*board_walkie_rx_sink)(board_walkie_rx_format_t format, const uint8_t *data,
                                     size_t bytes, void *ctx);

/* Samples as they come, on the receiving task: the sink must be short, must
 * not block, and must not touch the radio. One format for a whole receive,
 * except that the chip's FM16 may give way to IQ16 if its program does not
 * start. */
bool     board_walkie_rx_start(uint32_t hz, board_walkie_rx_sink sink, void *ctx);
void     board_walkie_rx_stop(void);
bool     board_walkie_rx_running(void);
/* dBm, read about every 10 ms; -127 when not receiving. */
float    board_walkie_rssi(void);
/* Streams that ended early and were re-armed: gaps in what was heard. */
uint32_t board_walkie_rx_restarts(void);
/* FM16: the in-channel power since the last call, a sum of |z|^2 in int16
 * units over `n` channel samples (walkie_rx_add_power). False, and nothing,
 * for IQ16, where the P4 measures it itself. */
bool     board_walkie_rx_take_power(double *sum, uint32_t *n);

/* ---- transmit ---- */

/* Fill dst[0..n) with modulation bits, MSB first, 1 = upper deviation. Called
 * from the transmitting task between radio accesses; it may block briefly (a
 * microphone read) but the radio's FIFO holds only ~20 ms. */
typedef void (*board_walkie_tx_source)(uint8_t *dst, size_t n, void *ctx);

typedef struct {
    uint32_t packets;      /* packets sent, the first included */
    uint32_t min_level;    /* lowest FIFO level seen while sending, of 256 */
    uint32_t gap_us_max;   /* longest time between a packet ending and the next starting */
    uint32_t air_ms;       /* total time on air */
} board_walkie_tx_stats_t;

/* Transmit at `hz` and `dbm` until *keep turns false, then drain and stop.
 * Blocks for the whole transmission: run it on its own task, never the LVGL
 * one. Returns false if the radio could not be taken or a command failed.
 * `stats` may be NULL. Receive is stopped and stays stopped. */
bool board_walkie_transmit(uint32_t hz, int dbm, board_walkie_tx_source src, void *ctx,
                           volatile bool *keep, board_walkie_tx_stats_t *stats);

#ifdef __cplusplus
}
#endif
