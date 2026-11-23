#include "cal_dates.h"

static const int CUM[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
static const int DIM[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};

bool cal_is_leap(int y)
{
    return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
}

int cal_days_in_month(int y, int m)
{
    if (m < 1 || m > 12) {
        return 0;
    }
    if (m == 2 && cal_is_leap(y)) {
        return 29;
    }
    return DIM[m - 1];
}

int cal_days_in_year(int y)
{
    return cal_is_leap(y) ? 366 : 365;
}

int cal_day_of_year(int y, int m, int d)
{
    if (m < 1 || m > 12) {
        return 0;
    }
    int n = CUM[m - 1] + d;
    if (m > 2 && cal_is_leap(y)) {
        n++;
    }
    return n;
}

/* Howard Hinnant's days_from_civil: exact for any proleptic Gregorian date and
 * free of libc, which is the point — the years view reaches back to 1900. */
long cal_days_from_civil(int y, int m, int d)
{
    y -= (m <= 2);
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (unsigned)((153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1);
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (long)era * 146097L + (long)doe - 719468L;
}

int cal_weekday(int y, int m, int d)
{
    /* Day 0 (1970-01-01) was a Thursday, which is index 3 when Monday is 0. */
    long days = cal_days_from_civil(y, m, d);
    int w = (int)((days + 3) % 7);
    return w < 0 ? w + 7 : w;
}

int cal_column(int y, int m, int d, int week_start)
{
    int w = cal_weekday(y, m, d) - week_start;
    return ((w % 7) + 7) % 7;
}

int cal_month_offset(int y, int m, int week_start)
{
    return cal_column(y, m, 1, week_start);
}

int cal_month_rows(int y, int m, int week_start)
{
    int cells = cal_month_offset(y, m, week_start) + cal_days_in_month(y, m);
    return (cells + 6) / 7;
}

/* p(y) — the weekday of 31 December, in the form the ISO rule needs. */
static int iso_p(int y)
{
    return (y + y / 4 - y / 100 + y / 400) % 7;
}

int cal_weeks_in_iso_year(int y)
{
    return (iso_p(y) == 4 || iso_p(y - 1) == 3) ? 53 : 52;
}

int cal_iso_week(int y, int m, int d)
{
    int doy = cal_day_of_year(y, m, d);
    int dow = cal_weekday(y, m, d) + 1;             /* ISO: 1 = Monday */
    int week = (doy - dow + 10) / 7;

    /* The first days of January often belong to the last week of the year
     * before, and the last days of December to week 1 of the year after. */
    if (week < 1) {
        return cal_weeks_in_iso_year(y - 1);
    }
    if (week > cal_weeks_in_iso_year(y)) {
        return 1;
    }
    return week;
}

int cal_iso_year(int y, int m, int d)
{
    int doy = cal_day_of_year(y, m, d);
    int dow = cal_weekday(y, m, d) + 1;
    int week = (doy - dow + 10) / 7;

    if (week < 1) {
        return y - 1;
    }
    if (week > cal_weeks_in_iso_year(y)) {
        return y + 1;
    }
    return y;
}

bool cal_add_months(int *y, int *m, int delta)
{
    if (!y || !m) {
        return false;
    }

    long total = (long)*y * 12 + (*m - 1) + delta;
    long ny = total / 12;
    long nm = total % 12;
    if (nm < 0) {
        nm += 12;
        ny -= 1;
    }

    bool clamped = false;
    if (ny < CAL_YEAR_MIN) {
        ny = CAL_YEAR_MIN;
        nm = 0;
        clamped = true;
    }
    if (ny > CAL_YEAR_MAX) {
        ny = CAL_YEAR_MAX;
        nm = 11;
        clamped = true;
    }

    *y = (int)ny;
    *m = (int)nm + 1;
    return !clamped;
}
