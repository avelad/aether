/*
 * The drawings: a picture in RGB565 painted by hand, since an app draws what
 * LVGL's widgets do not. Coordinates are pixels, colours 0xRRGGBB and
 * coverage goes from 0 to 1. What falls outside is not painted.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint16_t *px;
    int w, h;
} sky_pic_t;

uint32_t sky_mix(uint32_t a, uint32_t b, float t);
/* The sky's colour with the sun at this altitude. */
uint32_t sky_colour(float sun_alt);

void sky_dot(const sky_pic_t *p, int x, int y, uint32_t c, float cover);
void sky_fill(const sky_pic_t *p, int x, int y, int w, int h, uint32_t c, float cover);
void sky_disc(const sky_pic_t *p, float x, float y, float r, uint32_t c, float cover);
/* Of `width`, or dashed when `dash` is over 0: that many pixels on and off. */
void sky_ring(const sky_pic_t *p, float x, float y, float r, float width, float dash, uint32_t c, float cover);
void sky_line(const sky_pic_t *p, float x0, float y0, float x1, float y1, float width, uint32_t c, float cover);
/* Paints the corners as what is behind, to round them. */
void sky_round(const sky_pic_t *p, float r, uint32_t behind);
/* The moon as it is seen: elong from sky_moon_elong(); south of the equator
 * it is upside down. */
void sky_moon(const sky_pic_t *p, float x, float y, float r, float elong, bool south);
/* i: 0 Mercury .. 4 Saturn. */
void sky_planet(const sky_pic_t *p, float x, float y, float r, int i);

typedef enum { SKY_IC_METEOR, SKY_IC_SUN, SKY_IC_ECLIPSE, SKY_IC_MOON, SKY_IC_SAT } sky_icon_t;
/* A square of side `s`, centred on x, y. elong only for the moon's phase. */
void sky_icon(const sky_pic_t *p, float x, float y, float s, sky_icon_t i, uint32_t c, float elong);
