#pragma once
/* Continuous zoom over tiles that exist only at whole levels.
 *
 * world_pixels is the width of the whole Web Mercator world on screen; a
 * continuous zoom is any value of it. It is drawn with the tiles of one level,
 * each `edge` screen pixels wide, so world_pixels = edge << level.
 *
 * The level changes once a tile is magnified past MAPS_ZOOM_EDGE_UP or shrunk
 * below MAPS_ZOOM_EDGE_DOWN. The two thresholds are more than a factor of two
 * apart, so a level reached by crossing one of them is not undone by a
 * trembling finger: the gap is about 6 % of scale either way.
 *
 * PPA scaling has a 1/16 step, so `edge` is rounded to a multiple of 16
 * (TILE_PX * k / 16). *level is the current level on entry (the hysteresis
 * state) and the chosen one on return. minimum_world keeps the world at least
 * as wide as the screen. */
#define MAPS_ZOOM_EDGE_UP   424.0
#define MAPS_ZOOM_EDGE_DOWN 200.0
#define MAPS_ZOOM_LEVEL_MAX 19
void maps_zoom_resolve(double world_pixels, int minimum_world, int *level, int *edge);
