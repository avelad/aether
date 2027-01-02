/*
 * The photographs sx1262_sign.h decodes: the P4's parallel port (PARLIO)
 * samples V1's SX1262 MISO and BUSY pins, and the DMA fills a ring in PSRAM with
 * them, so nothing depends on when a task runs. Private to the board component.
 *
 * The SPI peripheral keeps both pins: this only listens to them. One user at a
 * time, all calls from one task.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SX_CAP_BLOCK  640               /* bytes: 1.024 ms at 2.5 million photographs a second */
#define SX_CAP_WIDE   2560              /* the same time at 10 million */
#define SX_CAP_BLOCKS 64                /* 65 ms */

/* A ring of SX_CAP_BLOCKS blocks of `block` bytes (a multiple of 128, under
 * 4096) and the DMA channel; false, and nothing held, without them. */
bool sx_cap_open(size_t block);
void sx_cap_close(void);

void sx_cap_start(int miso_pin, int busy_pin, uint32_t photos_per_s);
void sx_cap_stop(void);
/* The oldest full block, or NULL when there is none yet. *lost turns true when
 * the ring overran: start again. Give each block back with sx_cap_done(). */
const uint8_t *sx_cap_next(bool *lost);
void sx_cap_done(void);

#ifdef __cplusplus
}
#endif
