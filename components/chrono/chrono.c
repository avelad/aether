#include "chrono.h"

#include <stdio.h>

void chrono_format(int64_t ms, char *buf, size_t n, char dec, bool hundredths)
{
    if (!buf || n == 0) {
        return;
    }
    if (ms < 0) {
        ms = 0;
    }

    int64_t total_cs = ms / 10;              /* truncate, never round up: a
                                              * stopwatch reading 59.999 is not
                                              * yet at a minute */
    int cs = (int)(total_cs % 100);
    int64_t total_s = total_cs / 100;
    int s = (int)(total_s % 60);
    int64_t total_m = total_s / 60;
    int m = (int)(total_m % 60);
    int64_t h = total_m / 60;

    if (h > 0) {
        if (hundredths) {
            snprintf(buf, n, "%lld:%02d:%02d%c%02d", (long long)h, m, s, dec, cs);
        } else {
            snprintf(buf, n, "%lld:%02d:%02d", (long long)h, m, s);
        }
    } else {
        if (hundredths) {
            snprintf(buf, n, "%02d:%02d%c%02d", m, s, dec, cs);
        } else {
            snprintf(buf, n, "%02d:%02d", m, s);
        }
    }
}

int64_t chrono_ceil_seconds(int64_t ms)
{
    if (ms <= 0) {
        return 0;
    }
    return ((ms + 999) / 1000) * 1000;
}

void chrono_lap_extremes(const int64_t *laps, int count, int *best, int *worst)
{
    if (best) {
        *best = -1;
    }
    if (worst) {
        *worst = -1;
    }
    if (!laps || count < 3) {
        return;
    }

    int b = 0;
    int w = 0;
    for (int i = 1; i < count; i++) {
        if (laps[i] < laps[b]) {
            b = i;        /* strict: ties keep the earlier */
        }
        if (laps[i] > laps[w]) {
            w = i;
        }
    }
    if (laps[b] == laps[w]) {
        return;          /* every lap identical: no extremes */
    }
    if (best) {
        *best = b;
    }
    if (worst) {
        *worst = w;
    }
}

void chrono_end_time(int now_h, int now_m, int64_t ms, char *buf, size_t n, bool clock24)
{
    if (!buf || n == 0) {
        return;
    }
    if (ms < 0) {
        ms = 0;
    }

    /* Round to the nearest minute: "finishes at 10:07" is a promise about the
     * clock on the wall, and 10:06:31 reads as 10:07 there too. */
    int64_t mins = (chrono_ceil_seconds(ms) + 30000) / 60000;
    int64_t total = (int64_t)now_h * 60 + now_m + mins;
    int h = (int)((total / 60) % 24);
    int m = (int)(total % 60);
    if (h < 0) {
        h += 24;
    }

    if (clock24) {
        snprintf(buf, n, "%02d:%02d", h, m);
    } else {
        int h12 = h % 12;
        if (h12 == 0) {
            h12 = 12;
        }
        snprintf(buf, n, "%d:%02d %s", h12, m, h < 12 ? "AM" : "PM");
    }
}

void chrono_duration(int64_t seconds, char *buf, size_t n)
{
    if (!buf || n == 0) {
        return;
    }
    if (seconds < 0) {
        seconds = 0;
    }
    int64_t h = seconds / 3600;
    int m = (int)((seconds / 60) % 60);
    int s = (int)(seconds % 60);

    buf[0] = '\0';
    size_t len = 0;
    if (h > 0) {
        len += (size_t)snprintf(buf + len, n - len, "%lld h", (long long)h);
    }
    if (m > 0 && len < n) {
        len += (size_t)snprintf(buf + len, n - len, "%s%d min", len ? " " : "", m);
    }
    if ((s > 0 || seconds == 0) && len < n) {
        snprintf(buf + len, n - len, "%s%d s", len ? " " : "", s);
    }
}
