#pragma once
/* Composition of a scaled map view off the LVGL task (maps_raster.c). */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Immutable, reference-counted RGB565 pixels. A tile in the cache and a scene
 * waiting for the worker share one buffer; whoever unrefs last frees it. */
typedef struct maps_pixels maps_pixels_t;
maps_pixels_t *maps_pixels_take(uint8_t *data, size_t bytes);   /* owns data */
maps_pixels_t *maps_pixels_ref(maps_pixels_t *pixels);
void maps_pixels_unref(maps_pixels_t *pixels);
uint8_t *maps_pixels_data(maps_pixels_t *pixels);

/* A portrait or landscape screen at the smallest edge (200 px) needs 4 x 7
 * tiles, plus up to 15 parents drawn under missing ones. */
#define MAPS_RASTER_TILES 48

/* The camera a frame was drawn for: overlays project with these numbers, so
 * markers sit on the picture actually shown, not the one being made. */
typedef struct {
    double lat, lon;
    int zoom, edge, width, height;
} maps_view_t;

typedef struct {
    maps_pixels_t *pixels;      /* 256 x 256 source */
    int x, y, edge;             /* top-left and width on screen */
} maps_raster_tile_t;

typedef struct {
    maps_view_t view;
    unsigned count;
    /* The tiles cover every pixel, so the backdrop fill is skipped. */
    bool opaque;
    maps_raster_tile_t tiles[MAPS_RASTER_TILES];    /* drawn in order */
} maps_raster_scene_t;

typedef struct {
    maps_view_t view;
    maps_pixels_t *pixels;
    uint32_t hardware_ops, software_ops, elapsed_us;
} maps_raster_frame_t;

/* UI-task API. submit() takes its own references to the tiles; a scene not
 * yet started is replaced by a newer one. poll() hands over the newest
 * finished frame, whose pixels the caller unrefs once off screen, and then
 * calls release() so a worker waiting for a free buffer resumes. reset()
 * discards anything queued or finished; it never waits for the worker. */
bool maps_raster_submit(const maps_raster_scene_t *scene);
bool maps_raster_poll(maps_raster_frame_t *frame);
void maps_raster_release(void);
void maps_raster_reset(void);
/* One line on what the worker is doing and what has failed, for the log. */
void maps_raster_describe(char *out, size_t cap);
/* Scenes the worker has finished, wanted or not: its sign of life. */
unsigned maps_raster_frames(void);
#ifdef AETHER_SIM
/* Holds the worker mid-scene, as a PPA job that never completes would. */
void maps_raster_sim_stall(bool stall);
#endif
