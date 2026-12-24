/*
 * Where a satellite is and when it passes: the orbits CelesTrak publishes as
 * CSV, followed with SGP4, and what is seen of them from a place. Nothing
 * about the screen: test/host/test_sky_orbit.c checks it against the vectors
 * published with SGP4 and JPL Horizons.
 *
 * Times are Unix seconds in a double, angles are degrees.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sky_astro.h"

/* One satellite, ready to follow. The angles are in radians and the times in
 * minutes, as SGP4 has them. */
typedef struct {
    char name[25];
    int32_t norad;
    double epoch;
    float incl, ecc;
    double node, argp, mean; /* at the epoch */
    double n;                /* radians a minute */
    double dnode, dargp, dmean;
    double bstar, c1, c4, c5, d2, d3, d4;
    double t2, t3, t4, t5, node2;
    float omg, xm, delmo, sin_mean, eta;
    float a, sin_i, cos_i, con41, x1mth2, x7thm1, xl, ay;
    float reach;  /* how far from under it it is above the horizon, at most */
    float rate;   /* degrees a second it moves at most, as the ground does */
    bool simple;  /* a low perigee: fewer terms */
} sky_sat_t;

typedef struct {
    float x, y, z;  /* km, true equator and mean equinox of the date */
    float normal[3]; /* of the plane it moves in */
} sky_eci_t;

/* A line of the CSV. `col` is where each column is, from sky_csv_header().
 * False when the line is not an orbit this can follow: SGP4 without its part
 * for the high ones, over 225 minutes a turn. */
#define SKY_CSV_COLS 10
bool sky_csv_header(const char *line, int8_t col[SKY_CSV_COLS]);
bool sky_csv_line(const char *line, const int8_t col[SKY_CSV_COLS], sky_sat_t *out);
/* The start of the next line, or NULL. */
const char *sky_csv_next(const char *line);

/* False once it has fallen, or if its numbers make no sense that far away. */
bool sky_sat_at(const sky_sat_t *s, double t, sky_eci_t *out);

typedef struct {
    float alt, az, km;
} sky_look_t;
sky_look_t sky_look(const sky_eci_t *e, double t, const sky_place_t *at);
/* Metres a second that it moves away. */
float sky_sat_away(const sky_sat_t *s, double t, const sky_place_t *at);
/* The sun shines on it. */
bool sky_sat_lit(const sky_eci_t *e, double t);

typedef struct {
    double rise, top, set; /* over the horizon */
    float alt, az, km;     /* at the top */
    float az_rise, az_set;
    bool seen;             /* with the naked eye: lit, in the dark, over SKY_SEEN_MIN */
    double from, best, to; /* while it is seen */
    float from_alt, from_az, best_alt, best_az, to_alt, to_az;
} sky_pass_t;
#define SKY_SEEN_MIN 10.0f
#define SKY_SEEN_SUN (-6.0f) /* the sun has to be lower than this */

typedef enum { SKY_PASS_MORE, SKY_PASS_FOUND, SKY_PASS_END } sky_pass_step_t;
/* Looks for the next pass that begins between *t and `end` and reaches `min`.
 * MORE: `tries` positions were worked out and it is still looking; call again.
 * *t moves on by itself. One under way at *t counts, with its real beginning. */
sky_pass_step_t sky_pass_next(const sky_sat_t *s, const sky_place_t *at, double *t, double end, float min, int tries,
    sky_pass_t *out);
