/*
 * Where the sun, the moon and five planets are, from 1900 to 2100, and the
 * eclipses, phases, seasons and meteor showers that follow from it. No table
 * to download and nothing about the screen: test/host/test_sky.c checks it
 * against the USNO's and JPL's figures.
 *
 * Times are Unix seconds in a double, angles are degrees.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define SKY_YEAR_MIN 1900
#define SKY_YEAR_MAX 2100
#define SKY_DAY      86400.0

#define SKY_RISE_SUN  (-0.833f) /* the upper edge on the horizon, refraction included */
#define SKY_RISE_MOON (-0.833f)

typedef struct {
    float lat, lon; /* north and east positive */
} sky_place_t;

typedef enum {
    SKY_SUN, SKY_MOON, SKY_MERCURY, SKY_VENUS, SKY_MARS, SKY_JUPITER, SKY_SATURN,
    SKY_BODIES,
    SKY_FIXED /* a point among the stars: only as a sky_target_t */
} sky_body_t;

typedef struct {
    float lon, lat; /* ecliptic, of the date */
    float ra, dec;  /* equatorial, of the date */
    float km;       /* from the centre of the Earth */
    float mag;      /* planets */
    float elong;    /* planets: how far from the sun, 0 to 180 */
} sky_pos_t;

/* What is followed across the sky. ra and dec are only for SKY_FIXED. */
typedef struct {
    sky_body_t body;
    float ra, dec;
} sky_target_t;

typedef struct {
    float alt; /* seen from the ground, without refraction */
    float az;  /* from north, clockwise */
} sky_hz_t;

void sky_pos(sky_body_t b, double t, sky_pos_t *out);
/* Of a star or radiant, whose distance does not matter. */
sky_hz_t sky_hz_fixed(float ra, float dec, double t, const sky_place_t *at);
sky_hz_t sky_hz(const sky_target_t *what, double t, const sky_place_t *at);
/* The altitude the eye sees: refraction lifts what is near the horizon. */
float sky_seen(float alt);

/* The function whose crossings are looked for. */
typedef float (*sky_fn_t)(double t, const void *ctx);
typedef struct {
    double t;
    bool up;
} sky_cross_t;
/* Where fn goes through zero in [a, b], looking every `step` seconds. */
int sky_crossings(sky_fn_t fn, const void *ctx, double a, double b, double step, sky_cross_t *out, int max);

/* Where `what` crosses the altitude `alt`. */
int sky_alt_crossings(const sky_target_t *what, float alt, double a, double b, const sky_place_t *at,
    sky_cross_t *out, int max);
/* When it is highest, between a and b; one maximum is assumed. */
double sky_highest(const sky_target_t *what, double a, double b, const sky_place_t *at);

/* ------------------------------------------------------------------ the moon */

/* 0 new, 90 first quarter, 180 full, 270 last quarter. */
float sky_moon_elong(double t);
float sky_moon_lit(double t); /* 0 to 1 */
/* The first time after t the moon is at phase k (0 new .. 3 last quarter). */
double sky_next_phase(double t, int k);
#define SKY_SUPERMOON_KM 360000.0f

/* --------------------------------------------------------------- the seasons */

/* 0 March equinox, 1 June solstice, 2 September equinox, 3 December solstice. */
double sky_season(int year, int k);

/* -------------------------------------------------------------- the eclipses */

typedef struct {
    float sep, rs, rm; /* between the centres, and the two radii */
    float dx, dy;      /* of the moon from the sun: to the right, up */
    float cover;       /* of the sun's surface, 0 to 1 */
    sky_hz_t sun;
} sky_sun_ecl_t;
void sky_sun_eclipse_at(double t, const sky_place_t *at, sky_sun_ecl_t *out);

typedef enum { SKY_ECL_NONE, SKY_ECL_PARTIAL, SKY_ECL_ANNULAR, SKY_ECL_TOTAL } sky_ecl_kind_t;
typedef struct {
    sky_ecl_kind_t kind; /* here; NONE: elsewhere on the Earth only */
    double begin, max, end;
    double best;         /* the largest with the sun above the horizon */
    float cover;         /* at `best` */
    double tot_begin, tot_end; /* TOTAL and ANNULAR */
} sky_sun_local_t;
/* True if the new moon at t eclipses the sun somewhere; fills what is seen here. */
bool sky_sun_eclipse(double new_moon, const sky_place_t *at, sky_sun_local_t *out);

typedef struct {
    double max;
    float umbral, penumbral;  /* the magnitudes: how much of the diameter goes in */
    double pen[2], par[2], tot[2]; /* begin and end; 0 = it does not happen */
    bool any, whole;          /* the moon is up during some, or all of it */
} sky_moon_ecl_t;
bool sky_moon_eclipse(double full_moon, const sky_place_t *at, sky_moon_ecl_t *out);

typedef struct {
    float x, y;   /* the moon from the shadow's centre: east, north */
    float moon;   /* radii */
    float umbra, penumbra;
} sky_shadow_t;
void sky_shadow_at(double t, sky_shadow_t *out);

/* ---------------------------------------------------------------- the showers */

#define SKY_SHOWERS 7
typedef struct {
    float sun_lon; /* where the sun is at the peak, J2000 */
    uint16_t zhr;  /* meteors an hour, with a perfect sky */
    float ra, dec; /* where they come from */
} sky_shower_t;
extern const sky_shower_t SKY_SHOWER[SKY_SHOWERS];
double sky_shower_peak(int year, int i);

/* ----------------------------------------------------------------- the year */

typedef enum { SKY_EV_SHOWER, SKY_EV_SEASON, SKY_EV_SUN_ECLIPSE, SKY_EV_MOON_ECLIPSE, SKY_EV_PHASE } sky_ev_kind_t;
typedef struct {
    double t;
    uint8_t kind;
    uint8_t sub;  /* shower, season or phase; an eclipse's sky_ecl_kind_t here, or the moon's 1 = seen here */
    bool super;   /* a full moon near the Earth */
    float a;      /* sun covered here; the moon's umbral magnitude; a full moon's distance; the moon lit at a shower */
} sky_event_t;
#define SKY_EVENTS_MAX 80
/* Everything between a and b, in order. */
int sky_events(double a, double b, const sky_place_t *at, sky_event_t *out, int max);

/* ------------------------------------------------------------------ the dates */

double sky_utc(int y, int m, int d, int hour); /* months 1 to 12 */
void sky_ymd(double t, int *y, int *m, int *d); /* of the UTC day */
int sky_weekday(double t);                      /* 0 = Monday */
