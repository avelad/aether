/* Host test for the stopwatch/timer helpers: no hardware, no ESP-IDF, no LVGL.
 * Build+run with test/host/run.sh. */
#include <stdio.h>
#include <string.h>

#include "chrono.h"

static int fails;
#define CHECK(cond, msg)                 \
    do {                                 \
        if (!(cond)) {                   \
            printf("  FAIL: %s\n", msg); \
            fails++;                     \
        }                                \
    } while (0)

static void fmt(int64_t ms, char dec, bool cs, const char *want, const char *msg)
{
    char buf[32];
    chrono_format(ms, buf, sizeof buf, dec, cs);
    if (strcmp(buf, want) != 0) {
        printf("  FAIL: %s -> \"%s\", want \"%s\"\n", msg, buf, want);
        fails++;
    }
}

static void endt(int h, int m, int64_t ms, bool c24, const char *want, const char *msg)
{
    char buf[16];
    chrono_end_time(h, m, ms, buf, sizeof buf, c24);
    if (strcmp(buf, want) != 0) {
        printf("  FAIL: %s -> \"%s\", want \"%s\"\n", msg, buf, want);
        fails++;
    }
}

static void test_format(void)
{
    printf("elapsed formatting\n");
    fmt(0, ',', true, "00:00,00", "zero");
    fmt(-500, ',', true, "00:00,00", "negative clamps to zero");
    fmt(1234, ',', true, "00:01,23", "one second and change");
    fmt(65432, ',', true, "01:05,43", "past a minute");
    fmt(1234, '.', true, "00:01.23", "period separator for English");

    /* The rollover that quietly goes wrong: truncate, never round. */
    fmt(59999, ',', true, "00:59,99", "59.999 s is not yet a minute");
    fmt(60000, ',', true, "01:00,00", "exactly one minute");
    fmt(3599999, ',', true, "59:59,99", "the last hundredth before an hour");
    fmt(3600000, ',', true, "1:00:00,00", "an hour grows the field");
    fmt(3661230, ',', true, "1:01:01,23", "an hour, a minute and a second");
    fmt(86400000, ',', true, "24:00:00,00", "a full day keeps counting, not wrapping");

    printf("countdown formatting\n");
    fmt(0, ',', false, "00:00", "zero without hundredths");
    fmt(65432, ',', false, "01:05", "minutes and seconds only");
    fmt(3661230, ',', false, "1:01:01", "hours without hundredths");
}

static void test_ceil(void)
{
    printf("ceiling to whole seconds\n");
    CHECK(chrono_ceil_seconds(0) == 0, "zero stays zero");
    CHECK(chrono_ceil_seconds(1) == 1000, "1 ms rounds up to a second");
    CHECK(chrono_ceil_seconds(999) == 1000, "999 ms rounds up");
    CHECK(chrono_ceil_seconds(1000) == 1000, "an exact second does not grow");
    CHECK(chrono_ceil_seconds(1001) == 2000, "just past a second rounds up");
    CHECK(chrono_ceil_seconds(-5) == 0, "negative clamps");
    /* Together these mean a countdown never shows 0 while time remains. */
    char buf[16];
    chrono_format(chrono_ceil_seconds(1), buf, sizeof buf, ',', false);
    CHECK(strcmp(buf, "00:01") == 0, "1 ms left still displays as 1 second");
}

static void test_extremes(void)
{
    printf("lap extremes\n");
    int b = 99, w = 99;

    int64_t two[] = {5000, 7000};
    chrono_lap_extremes(two, 2, &b, &w);
    CHECK(b == -1 && w == -1, "two laps get no fastest/slowest");

    int64_t three[] = {5000, 7000, 6000};
    chrono_lap_extremes(three, 3, &b, &w);
    CHECK(b == 0 && w == 1, "three laps: fastest first, slowest second");

    int64_t five[] = {6000, 4000, 8000, 4000, 8000};
    chrono_lap_extremes(five, 5, &b, &w);
    CHECK(b == 1, "a tied fastest keeps the earlier lap");
    CHECK(w == 2, "a tied slowest keeps the earlier lap");

    int64_t same[] = {5000, 5000, 5000};
    chrono_lap_extremes(same, 3, &b, &w);
    CHECK(b == -1 && w == -1, "identical laps have no extremes to show");

    chrono_lap_extremes(NULL, 5, &b, &w);
    CHECK(b == -1 && w == -1, "NULL list is refused");
}

static void test_end_time(void)
{
    printf("finish time on the wall clock\n");
    endt(9, 41, 25 * 60000, true, "10:06", "25 minutes from 09:41");
    endt(23, 50, 20 * 60000, true, "00:10", "wrapping past midnight");
    endt(9, 41, 0, true, "09:41", "a zero timer finishes now");
    endt(13, 5, 60000, false, "1:06 PM", "13:06 reads as 1:06 PM");
    endt(0, 30, 60000, false, "12:31 AM", "midnight hour shows as 12 AM");
    endt(12, 0, 60000, false, "12:01 PM", "noon shows as 12 PM");
    /* 90 s rounds to 2 minutes, not 1. */
    endt(10, 0, 90000, true, "10:02", "seconds round to the nearest minute");
}

static void dur(int64_t secs, const char *want, const char *msg)
{
    char buf[32];
    chrono_duration(secs, buf, sizeof buf);
    if (strcmp(buf, want) != 0) {
        printf("  FAIL: %s -> \"%s\", want \"%s\"\n", msg, buf, want);
        fails++;
    }
}

static void test_duration(void)
{
    printf("duration words\n");
    dur(300, "5 min", "a preset");
    dur(5400, "1 h 30 min", "an hour and a half");
    dur(45, "45 s", "seconds only");
    dur(150, "2 min 30 s", "minutes and seconds");
    dur(3600, "1 h", "a whole hour");
    dur(3605, "1 h 5 s", "an hour and five seconds: no 0 min");
    dur(86399, "23 h 59 min 59 s", "the rollers' maximum");
    dur(0, "0 s", "nothing");
    dur(-3, "0 s", "negative clamps");
    char tiny[6];   /* "1 h 30 min" does not fit: cut, terminated, no overrun */
    chrono_duration(5400, tiny, sizeof tiny);
    if (strcmp(tiny, "1 h 3") != 0) {
        printf("  FAIL: truncation -> \"%s\", want \"1 h 3\"\n", tiny);
        fails++;
    }
}

int main(void)
{
    test_duration();
    test_format();
    test_ceil();
    test_extremes();
    test_end_time();

    if (fails) {
        printf("\n%d chrono test(s) failed.\n", fails);
        return 1;
    }
    printf("\nAll chrono tests passed.\n");
    return 0;
}
