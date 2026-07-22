/*
 * cal_dates — proleptic Gregorian calendar arithmetic for the Calendar app.
 *
 * Pure C: no LVGL, no ESP-IDF, no libc time. That is deliberate on two counts.
 * It makes the fiddly parts host-testable (test/host/test_cal_dates.c), and it
 * keeps the calendar working outside the range of `time_t` — the years view
 * goes back to 1900, which no epoch on this device can express.
 *
 * Weekdays are 0 = Monday … 6 = Sunday throughout. Which column a weekday
 * lands in is a separate, locale-dependent question: see cal_column().
 */
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The span the Calendar offers. Bounded because an "infinite" scroll still has
 * to stop, and because a year picker needs a finite list. */
#define CAL_YEAR_MIN 1900
#define CAL_YEAR_MAX 2100

bool cal_is_leap(int year);
int  cal_days_in_month(int year, int month);      /* month 1-12 */
int  cal_days_in_year(int year);
int  cal_day_of_year(int year, int month, int day);

/* 0 = Monday … 6 = Sunday. */
int cal_weekday(int year, int month, int day);

/* Column this date occupies in a grid whose first column is `week_start`
 * (0 = Monday, 6 = Sunday). */
int cal_column(int year, int month, int day, int week_start);

/* Blank cells before the 1st in a month grid — i.e. cal_column() of day 1. */
int cal_month_offset(int year, int month, int week_start);

/* Rows a month needs in a 7-column grid (4-6). A fixed 6 is common, but
 * knowing the real count lets a scrolling view size each block honestly. */
int cal_month_rows(int year, int month, int week_start);

/* ISO 8601 week number, 1-53. The week owning a date can belong to the
 * neighbouring year — cal_iso_year() says which. */
int cal_iso_week(int year, int month, int day);
int cal_iso_year(int year, int month, int day);
int cal_weeks_in_iso_year(int year);              /* 52 or 53 */

/* Days since 1970-01-01, negative before it. Exposed because the app needs a
 * single comparable number for "is this the same day as today". */
long cal_days_from_civil(int year, int month, int day);

/* Step a year/month pair by `delta` months, clamped to [CAL_YEAR_MIN,
 * CAL_YEAR_MAX]. Returns false if the clamp bit, so a scroller can stop. */
bool cal_add_months(int *year, int *month, int delta);

#ifdef __cplusplus
}
#endif
