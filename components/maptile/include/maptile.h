/*
 * maptile — the zoom-0 world tile, compiled in.
 *
 * Without it a device with no microSD and no network shows a grey map. One
 * tile is enough to place yourself on the planet, and z0 is the only zoom
 * level where a single tile covers everything.
 *
 * Held as JPEG, the same format as every tile on the card, and decoded through
 * the same call: roughly a tenth of the flash of raw RGB565 (128 KB), and one
 * code path instead of two. The simulator decodes JPEG in software.
 */
#pragma once

#include <stdint.h>

#define MAPTILE_PX    256
#define MAPTILE_BYTES (MAPTILE_PX * MAPTILE_PX * 2)   /* size once decoded */

extern const uint8_t  maptile_z0_jpeg[];
extern const unsigned maptile_z0_jpeg_len;
