/* Host test for the calendar arithmetic: no hardware, no ESP-IDF, no LVGL.
 * Build+run with test/host/run.sh.
 *
 * Every expectation here was generated from Python's datetime rather than
 * written from memory — the last time constants were hand-derived in this repo
 * the test caught the author, not the code. */
#include <stdio.h>

#include "cal_dates.h"

static int fails;
#define CHECK(cond, msg)                 \
    do {                                 \
        if (!(cond)) {                   \
            printf("  FAIL: %s\n", msg); \
            fails++;                     \
        }                                \
    } while (0)

static void eqi(int got, int want, const char *msg)
{
    if (got != want) {
        printf("  FAIL: %s -> %d, want %d\n", msg, got, want);
        fails++;
    }
}

static void test_leap(void)
{
    printf("leap years\n");
    CHECK(!cal_is_leap(1900), "1900 is not leap (century, not divisible by 400)");
    CHECK(cal_is_leap(2000), "2000 is leap (divisible by 400)");
    CHECK(cal_is_leap(2024), "2024 is leap");
    CHECK(!cal_is_leap(2026), "2026 is not leap");
    CHECK(!cal_is_leap(2100), "2100 is not leap");
    eqi(cal_days_in_month(2024, 2), 29, "February 2024 has 29 days");
    eqi(cal_days_in_month(1900, 2), 28, "February 1900 has 28 days");
    eqi(cal_days_in_month(2026, 7), 31, "July has 31 days");
    eqi(cal_days_in_month(2026, 4), 30, "April has 30 days");
    eqi(cal_days_in_year(2024), 366, "2024 has 366 days");
    eqi(cal_days_in_year(2026), 365, "2026 has 365 days");
    eqi(cal_days_in_month(2026, 0), 0, "month 0 is rejected");
    eqi(cal_days_in_month(2026, 13), 0, "month 13 is rejected");
}

static void test_weekday(void)
{
    printf("weekdays (0 = Monday)\n");
    eqi(cal_weekday(2026, 7, 21), 1, "2026-07-21 is a Tuesday");
    eqi(cal_weekday(2026, 7, 1), 2, "2026-07-01 is a Wednesday");
    eqi(cal_weekday(1970, 1, 1), 3, "the epoch was a Thursday");
    eqi(cal_weekday(1900, 1, 1), 0, "1900-01-01 was a Monday");
    eqi(cal_weekday(2100, 12, 31), 4, "2100-12-31 is a Friday");
    eqi(cal_weekday(2024, 2, 29), 3, "the leap day 2024 was a Thursday");
    /* Before the epoch the day count goes negative; the modulo must not. */
    CHECK(cal_weekday(1900, 1, 1) >= 0 && cal_weekday(1900, 1, 1) <= 6, "pre-epoch weekday stays in range");
    eqi((int)cal_days_from_civil(1900, 1, 1), -25567, "days before the epoch are negative");
    eqi((int)cal_days_from_civil(1970, 1, 1), 0, "the epoch is day zero");
}

static void test_columns(void)
{
    printf("grid columns and month offsets\n");
    /* Monday-first (ES/FR/DE/IT/PT and international EN). */
    eqi(cal_month_offset(2026, 7, 0), 2, "July 2026 starts in the third column, Monday-first");
    eqi(cal_column(2026, 7, 21, 0), 1, "the 21st sits in the Tuesday column");
    /* Sunday-first (US), switchable at runtime. */
    eqi(cal_month_offset(2026, 7, 6), 3, "July 2026 starts one column later, Sunday-first");
    eqi(cal_column(2026, 7, 21, 6), 2, "the 21st shifts with the week start");
    eqi(cal_month_offset(2026, 6, 0), 0, "June 2026 starts exactly on Monday");
    eqi(cal_month_rows(2026, 7, 0), 5, "July 2026 needs 5 rows Monday-first");
    eqi(cal_month_rows(2026, 8, 0), 6, "August 2026 needs 6 rows Monday-first");
    /* The rare exact fit: February 2026 begins on a Sunday and has 28 days, so
     * Sunday-first it is precisely four weeks and no blank cells at all. */
    eqi(cal_month_rows(2026, 2, 6), 4, "February 2026 fits in exactly 4 rows Sunday-first");
    eqi(cal_month_offset(2026, 2, 6), 0, "…starting flush in the first column");
    eqi(cal_month_rows(2026, 2, 0), 5, "the same month needs 5 rows Monday-first");
}

static void test_day_of_year(void)
{
    printf("day of year\n");
    eqi(cal_day_of_year(2026, 7, 21), 202, "2026-07-21 is day 202");
    eqi(cal_day_of_year(2026, 1, 1), 1, "1 January is day 1");
    eqi(cal_day_of_year(2026, 12, 31), 365, "31 December in a common year");
    eqi(cal_day_of_year(2024, 12, 31), 366, "31 December in a leap year");
    eqi(cal_day_of_year(2024, 3, 1), 61, "1 March after a leap day");
    eqi(cal_day_of_year(2026, 3, 1), 60, "1 March without one");
}

/* The interesting part: a week belongs to the year holding its Thursday, so
 * early January and late December routinely land in the neighbouring year. */
static void test_iso_week(void)
{
    printf("ISO week numbers\n");
    eqi(cal_iso_week(2026, 7, 21), 30, "2026-07-21 is in week 30");
    eqi(cal_iso_week(2026, 1, 1), 1, "2026-01-01 is already week 1");
    eqi(cal_iso_year(2026, 1, 1), 2026, "…and belongs to 2026");

    eqi(cal_iso_week(2025, 12, 29), 1, "2025-12-29 is week 1");
    eqi(cal_iso_year(2025, 12, 29), 2026, "…of 2026, not 2025");

    eqi(cal_iso_week(2021, 1, 1), 53, "2021-01-01 is week 53");
    eqi(cal_iso_year(2021, 1, 1), 2020, "…of 2020");

    eqi(cal_iso_week(2016, 1, 1), 53, "2016-01-01 is week 53");
    eqi(cal_iso_year(2016, 1, 1), 2015, "…of 2015");

    eqi(cal_iso_week(2000, 1, 1), 52, "2000-01-01 is week 52");
    eqi(cal_iso_year(2000, 1, 1), 1999, "…of 1999");

    eqi(cal_iso_week(2005, 1, 1), 53, "2005-01-01 is week 53");
    eqi(cal_iso_year(2005, 1, 1), 2004, "…of 2004");
    eqi(cal_iso_week(2005, 1, 3), 1, "2005-01-03 starts week 1");
    eqi(cal_iso_year(2005, 1, 3), 2005, "…of 2005");

    eqi(cal_iso_week(2015, 12, 31), 53, "2015-12-31 is week 53 of its own year");
    eqi(cal_iso_year(2015, 12, 31), 2015, "…still 2015");

    eqi(cal_iso_week(1900, 1, 1), 1, "the earliest year we offer");
    eqi(cal_iso_week(2100, 12, 31), 52, "the latest year we offer");
    eqi(cal_iso_week(2024, 2, 29), 9, "the leap day 2024");

    printf("weeks per ISO year\n");
    eqi(cal_weeks_in_iso_year(1900), 52, "1900 has 52 weeks");
    eqi(cal_weeks_in_iso_year(2004), 53, "2004 has 53");
    eqi(cal_weeks_in_iso_year(2015), 53, "2015 has 53");
    eqi(cal_weeks_in_iso_year(2020), 53, "2020 has 53");
    eqi(cal_weeks_in_iso_year(2026), 53, "2026 has 53");
    eqi(cal_weeks_in_iso_year(2100), 52, "2100 has 52");
}

static void test_add_months(void)
{
    printf("month stepping and clamping\n");
    int y = 2026, m = 7;
    CHECK(cal_add_months(&y, &m, 1), "stepping forward one month succeeds");
    CHECK(y == 2026 && m == 8, "July + 1 = August 2026");

    y = 2026;
    m = 12;
    cal_add_months(&y, &m, 1);
    CHECK(y == 2027 && m == 1, "December rolls into January of the next year");

    y = 2026;
    m = 1;
    cal_add_months(&y, &m, -1);
    CHECK(y == 2025 && m == 12, "January rolls back into December");

    y = 2026;
    m = 7;
    cal_add_months(&y, &m, -18);
    CHECK(y == 2025 && m == 1, "stepping back 18 months");

    /* The scroller relies on the false return to know it has hit the end. */
    y = CAL_YEAR_MIN;
    m = 1;
    CHECK(!cal_add_months(&y, &m, -1), "stepping below the range reports the clamp");
    CHECK(y == CAL_YEAR_MIN && m == 1, "…and stays at the first month");

    y = CAL_YEAR_MAX;
    m = 12;
    CHECK(!cal_add_months(&y, &m, 1), "stepping above the range reports the clamp");
    CHECK(y == CAL_YEAR_MAX && m == 12, "…and stays at the last month");

    CHECK(!cal_add_months(NULL, &m, 1), "NULL year is refused");
}

int main(void)
{
    test_leap();
    test_weekday();
    test_columns();
    test_day_of_year();
    test_iso_week();
    test_add_months();

    if (fails) {
        printf("\n%d calendar date test(s) failed.\n", fails);
        return 1;
    }
    printf("\nAll calendar date tests passed.\n");
    return 0;
}
