#include "sky_local.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "sky_astro.h"

const char *sky_stamp_clock(const char *stamp)
{
    const char *p = strrchr(stamp, ':');
    if (!p) {
        return stamp;
    }
    while (p > stamp && p[-1] != ' ') {
        p--;
    }
    return p;
}

/* The numbers written before the clock, in order of size; at most three. */
static int numbers(const char *s, const char *end, int out[3])
{
    int n = 0;
    while (s < end && n < 3) {
        if (*s < '0' || *s > '9') {
            s++;
            continue;
        }
        char *next;
        const int v = (int)strtol(s, &next, 10);
        s = next;
        int i = n++;
        for (; i > 0 && out[i - 1] > v; i--) {
            out[i] = out[i - 1];
        }
        out[i] = v;
    }
    return n;
}

static bool same_date(const char *stamp, const char *clock, double local)
{
    int y;
    int m;
    int d;
    int got[3] = {0};
    sky_ymd(local, &y, &m, &d);
    if (numbers(stamp, clock, got) == 2) { /* the month in letters */
        return got[0] == d && got[1] == y;
    }
    return got[0] == (d < m ? d : m) && got[1] == (d < m ? m : d) && got[2] == y;
}

int sky_zone_minutes(const char *stamp, double t)
{
    const char *clock = sky_stamp_clock(stamp);
    char *p;
    int h = (int)strtol(clock, &p, 10);
    if (*p != ':') {
        return 0;
    }
    const int min = (int)strtol(p + 1, &p, 10);
    if (strstr(p, "AM") || strstr(p, "PM")) {
        h = h % 12 + (strstr(p, "PM") ? 12 : 0);
    }
    const double utc = floor(t / 60);
    const int utc_min = (int)(utc - 1440 * floor(utc / 1440));
    const int east = (h * 60 + min - utc_min + 1440) % 1440;
    /* The same clock is that many minutes ahead or the rest of a day behind;
     * between 10 and 14 hours there are zones on both sides, and the date
     * tells them apart. */
    if (east <= 600 || (east <= 840 && same_date(stamp, clock, (utc + east) * 60))) {
        return east;
    }
    return east - 1440;
}
