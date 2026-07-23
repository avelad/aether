/*
 * conv_engine — unit conversion for the Calculator's converter mode.
 *
 * Pure C: no LVGL, no ESP-IDF, no hardware, so it is host-tested next to
 * calc_engine, cal_dates and chrono. The engine owns the factors and the
 * arithmetic; the app owns the localized unit names. Symbols (km, ft) are
 * language-neutral and live here.
 *
 * `double` throughout: a length category holding both the light-year (~1e16 m)
 * and, elsewhere, the electron-volt (~1e-19 J) spans 35 orders of magnitude,
 * which float's 7 digits cannot hold.
 *
 * Categories are ordered most-used-first, deliberately not alphabetically —
 * six languages would reshuffle an alphabetical list on every switch.
 */
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    CONV_LENGTH,
    CONV_MASS,
    CONV_TEMP,       /* special: offset, not a factor */
    CONV_SPEED,
    CONV_AREA,
    CONV_VOLUME,     /* US and Imperial units both present, labelled */
    CONV_TIME,
    CONV_DATA,       /* decimal (kB) and binary (KiB) both present */
    CONV_ENERGY,
    CONV_POWER,
    CONV_PRESSURE,
    CONV_FORCE,
    CONV_ANGLE,
    CONV_FUEL,       /* special: some units are inverse (L/100km) */
    CONV_CATEGORY_COUNT,
} conv_cat_t;

int         conv_category_count(void);
int         conv_unit_count(conv_cat_t cat);
/* Language-neutral symbol, e.g. "km", "ft", "°C". "" if out of range. */
const char *conv_unit_symbol(conv_cat_t cat, int unit);

/* Convert `value` from unit index `from` to `to` within `cat`. Out-of-range
 * indices or an unknown category return 0. Handles the offset (temperature)
 * and inverse (fuel) categories internally, so callers never special-case. */
double conv_apply(conv_cat_t cat, int from, int to, double value);

/* Format a converted result for the display: enough significant digits to be
 * useful across the huge dynamic range, trailing zeros stripped, `dec` as the
 * decimal separator (the UI language picks it). */
void conv_format(double v, char *buf, unsigned n, char dec);

#ifdef __cplusplus
}
#endif
