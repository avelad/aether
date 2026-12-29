#include "os_fmt.h"

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "os_i18n.h"
#include "os_words.h"
#include "os_fmt_i18n_T.inc"

#define UNKNOWN "\xE2\x80\x94"
#define NOW_S   5

static const char *T(int id)
{
    return T_STR[os_i18n_lang()][id];
}

char os_fmt_mark(void)
{
    return os_i18n_lang() == OS_LANG_EN ? '.' : ',';
}

void os_fmt_num(char *out, size_t cap, double v, int min_dec, int max_dec)
{
    if (!isfinite(v)) {
        snprintf(out, cap, "%s", UNKNOWN);
        return;
    }
    char t[40];
    max_dec = max_dec < 0 ? 0 : max_dec;
    max_dec = max_dec > 6 ? 6 : max_dec;
    int n = snprintf(t, sizeof t, "%.*f", max_dec, v);
    if (n < 0 || (size_t)n >= sizeof t) { /* no figure here has 32 digits */
        snprintf(out, cap, "%s", UNKNOWN);
        return;
    }
    char *mark = strchr(t, '.');
    if (mark) {
        int dec = max_dec;
        while (dec > min_dec && t[n - 1] == '0') {
            t[--n] = '\0';
            dec--;
        }
        if (dec == 0) {
            *mark = '\0';
        } else {
            *mark = os_fmt_mark();
        }
    }
    /* Rounded to nothing, it has no sign. */
    const bool zero = t[0] == '-' && strspn(t + 1, "0.,") == strlen(t + 1);
    snprintf(out, cap, "%s", zero ? t + 1 : t);
}

void os_fmt_unit(char *out, size_t cap, double v, int dec, const char *unit)
{
    char n[40];
    os_fmt_num(n, sizeof n, v, dec, dec);
    snprintf(out, cap, "%s %s", n, unit);
}

void os_fmt_dbm(char *out, size_t cap, double dbm)
{
    os_fmt_unit(out, cap, dbm, 0, "dBm");
}

void os_fmt_percent(char *out, size_t cap, double v, int dec)
{
    char n[40];
    os_fmt_num(n, sizeof n, v, dec, dec);
    snprintf(out, cap, T(T_PERCENT), n);
}

void os_fmt_mhz(char *out, size_t cap, uint32_t hz, int min_dec, int max_dec)
{
    char n[40];
    os_fmt_num(n, sizeof n, hz / 1e6, min_dec, max_dec);
    snprintf(out, cap, "%s MHz", n);
}

void os_fmt_distance(char *out, size_t cap, double metres)
{
    if (metres < 995) { /* to ten metres from a hundred: a radio fix is no better */
        os_fmt_unit(out, cap, metres < 100 ? metres : round(metres / 10) * 10, 0, "m");
    } else {
        os_fmt_unit(out, cap, metres / 1000, metres < 9950 ? 1 : 0, "km");
    }
}

void os_fmt_coords(char *out, size_t cap, double lat, double lon, int dec)
{
    char a[24];
    char o[24];
    os_fmt_num(a, sizeof a, lat, dec, dec);
    os_fmt_num(o, sizeof o, lon, dec, dec);
    snprintf(out, cap, os_fmt_mark() == '.' ? "%s, %s" : "%s; %s", a, o);
}

void os_fmt_bytes(char *out, size_t cap, uint64_t bytes)
{
    const double kb = (double)bytes / 1024;
    if (bytes < 1024) {
        os_fmt_unit(out, cap, (double)bytes, 0, "B");
    } else if (kb < 1023.5) {
        os_fmt_unit(out, cap, kb, 0, "kB");
    } else if (kb < 1023.95 * 1024) {
        os_fmt_unit(out, cap, kb / 1024, 1, "MB");
    } else {
        os_fmt_unit(out, cap, kb / 1024 / 1024, 1, "GB");
    }
}

static void span(char *out, size_t cap, int64_t seconds, int days_id)
{
    if (seconds < 0) {
        snprintf(out, cap, "%s", UNKNOWN);
    } else if (seconds < 60) {
        snprintf(out, cap, "%d s", (int)seconds);
    } else if (seconds < 3600) {
        snprintf(out, cap, "%d min", (int)(seconds / 60));
    } else if (seconds < 86400) {
        snprintf(out, cap, "%d h", (int)(seconds / 3600));
    } else {
        const int64_t days = seconds / 86400;
        const int d = days > 99999 ? 99999 : (int)days;
        snprintf(out, cap, T(d == 1 ? T_DAY : days_id), d);
    }
}

void os_fmt_span(char *out, size_t cap, int64_t seconds)
{
    span(out, cap, seconds, T_DAYS);
}

void os_fmt_ago(char *out, size_t cap, int64_t seconds)
{
    if (seconds < 0) {
        snprintf(out, cap, "%s", UNKNOWN);
    } else if (seconds < NOW_S) {
        snprintf(out, cap, "%s", os_word(OS_W_NOW));
    } else {
        char s[32];
        span(s, sizeof s, seconds, T_DAYS_AGO); /* German: "3 Tage", "vor 3 Tagen" */
        snprintf(out, cap, T(T_AGO), s);
    }
}

void os_fmt_transfer(char *out, size_t cap, uint64_t done, uint64_t total, uint32_t bytes_per_s)
{
    char size[48];
    if (total) {
        char all[24];
        char part[24];
        os_fmt_bytes(all, sizeof all, total);
        /* What has arrived in the unit of the total, which is said once. */
        const char *unit = strchr(all, ' ');
        int power = 0;
        while (power < 3 && unit[1] != "BkMG"[power]) {
            power++;
        }
        os_fmt_num(part, sizeof part, ldexp((double)(done < total ? done : total), -10 * power),
            power > 1 ? 1 : 0, power > 1 ? 1 : 0);
        snprintf(size, sizeof size, T(T_OF), part, all);
    } else {
        os_fmt_bytes(size, sizeof size, done);
    }
    if (!bytes_per_s) {
        snprintf(out, cap, "%s", size);
        return;
    }
    char rate[24];
    os_fmt_bytes(rate, sizeof rate, bytes_per_s);
    if (total <= done) {
        snprintf(out, cap, "%s \xC2\xB7 %s/s", size, rate);
        return;
    }
    char time[32];
    char left[48];
    os_fmt_span(time, sizeof time, (int64_t)((total - done + bytes_per_s - 1) / bytes_per_s));
    snprintf(left, sizeof left, T(T_LEFT), time);
    snprintf(out, cap, "%s \xC2\xB7 %s/s \xC2\xB7 %s", size, rate, left);
}

uint32_t os_fmt_rate(os_fmt_rate_t *r, uint64_t done, int64_t now_us)
{
    const int64_t us = now_us - r->at_us;
    if (!r->at_us || done < r->done) { /* the first look, or another transfer */
        *r = (os_fmt_rate_t){.done = done, .at_us = now_us};
    } else if (us >= 1000000) {
        r->bytes_per_s = (uint32_t)((done - r->done) * 1000000 / (uint64_t)us);
        r->done = done;
        r->at_us = now_us;
    }
    return r->bytes_per_s;
}
