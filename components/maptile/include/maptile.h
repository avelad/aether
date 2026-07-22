/*
 * maptile — the zoom-0 world tile, compiled in.
 *
 * Without it a device with no microSD and no network shows a grey map. One
 * tile is enough to place yourself on the planet, and z0 is the only zoom
 * level where a single tile covers everything.
 *
 * Already decoded to RGB565 so it drops straight into the tile cache with no
 * decoder involved — which also means it renders in the simulator, where there
 * is no hardware JPEG unit.
 */
#pragma once

#include <stdint.h>

#define MAPTILE_PX    256
#define MAPTILE_BYTES (MAPTILE_PX * MAPTILE_PX * 2)

extern const uint8_t maptile_z0_rgb565[MAPTILE_BYTES];
