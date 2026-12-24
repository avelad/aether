/*
 * Local time for any date, from the one thing the API offers: a date and a
 * clock written in the device's zone and the user's format (os_time_stamp).
 */
#pragma once

#include <stdint.h>

/* Minutes east of UTC that `stamp`, written for the UTC time t, was made with. */
int sky_zone_minutes(const char *stamp, double t);
/* The clock at the end of a stamp: "13:34", "1:34 PM". */
const char *sky_stamp_clock(const char *stamp);
