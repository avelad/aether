/* Host test for the alarm scheduler: no hardware, no ESP-IDF, no LVGL.
 *
 * Every expected value is worked out from the clock by hand, never read back
 * from the code — a scheduler that agrees with itself would happily ring a
 * Monday alarm every minute all Monday morning. Build+run with test/host/run.sh.
 */
#include <stdio.h>
#include <string.h>

#include "alarm_sched.h"

static int fails;

#define MIN  60
#define HOUR 3600
#define DAY  86400
#define WEEK 604800

static void eq(int32_t got, int32_t want, const char *msg)
{
    if (got != want) {
        printf("  FAIL: %s -> %d, want %d\n", msg, got, want);
        fails++;
    }
}

#define CHECK(c, m)                    \
    do {                               \
        if (!(c)) {                    \
            printf("  FAIL: %s\n", m); \
            fails++;                   \
        }                              \
    } while (0)

static alarm_t mk(int h, int m, unsigned days)
{
    alarm_t a = {0};
    a.hour = (uint8_t)h;
    a.minute = (uint8_t)m;
    a.days = (uint8_t)days;
    a.enabled = true;
    return a;
}
static alarm_now_t at(int wday, int h, int m, int s)
{
    alarm_now_t n = {wday, h, m, s};
    return n;
}

static void test_one_shot(void)
{
    printf("one-shot (no repeat)\n");
    alarm_t a = mk(7, 0, 0);

    /* 06:00 Wednesday -> one hour away. */
    alarm_now_t n = at(3, 6, 0, 0);
    eq(alarm_seconds_until(&a, &n), HOUR, "07:00 seen at 06:00 is 1 h");

    /* 07:01 -> it went past, so tomorrow: 23 h 59 m. */
    n = at(3, 7, 1, 0);
    eq(alarm_seconds_until(&a, &n), 23 * HOUR + 59 * MIN, "07:00 seen at 07:01 is tomorrow");

    /* Exactly its own instant -> a full day, NOT zero. */
    n = at(3, 7, 0, 0);
    eq(alarm_seconds_until(&a, &n), DAY, "07:00 seen at 07:00 is tomorrow, not now");

    /* Seconds count: 06:59:30 -> 30 s. */
    n = at(3, 6, 59, 30);
    eq(alarm_seconds_until(&a, &n), 30, "07:00 seen at 06:59:30 is 30 s");

    /* Midnight alarm seen just before midnight. */
    alarm_t mid = mk(0, 0, 0);
    n = at(3, 23, 59, 59);
    eq(alarm_seconds_until(&mid, &n), 1, "00:00 seen at 23:59:59 is 1 s");

    CHECK(alarm_is_one_shot(&a), "no weekday mask means one-shot");
}

static void test_repeat_same_day(void)
{
    printf("repeating, the off-by-one that ships broken\n");
    alarm_t mon = mk(7, 0, ALARM_MON);

    /* Monday 06:00 -> later today. */
    alarm_now_t n = at(1, 6, 0, 0);
    eq(alarm_seconds_until(&mon, &n), HOUR, "Monday 07:00 seen Monday 06:00");

    /* Monday 07:01 -> NEXT Monday. One week less the minute that has passed. */
    n = at(1, 7, 1, 0);
    eq(alarm_seconds_until(&mon, &n), WEEK - MIN, "Monday 07:00 seen Monday 07:01 is next week");

    /* Monday exactly 07:00 -> next week, never zero. */
    n = at(1, 7, 0, 0);
    eq(alarm_seconds_until(&mon, &n), WEEK, "Monday 07:00 seen at exactly 07:00");

    /* Tuesday -> six days out. */
    n = at(2, 7, 0, 0);
    eq(alarm_seconds_until(&mon, &n), 6 * DAY, "Monday alarm seen Tuesday 07:00");

    /* Sunday -> tomorrow. */
    n = at(0, 12, 0, 0);
    eq(alarm_seconds_until(&mon, &n), 19 * HOUR, "Monday 07:00 seen Sunday noon");

    CHECK(!alarm_is_one_shot(&mon), "a weekday mask means repeating");
}

static void test_week_wrap(void)
{
    printf("wrapping Saturday into Sunday\n");
    alarm_t sun = mk(9, 0, ALARM_SUN);

    /* Saturday 10:00 -> tomorrow 09:00 = 23 h. */
    alarm_now_t n = at(6, 10, 0, 0);
    eq(alarm_seconds_until(&sun, &n), 23 * HOUR, "Sunday alarm seen Saturday");

    /* Sunday 09:30 -> next Sunday, less the half hour. */
    n = at(0, 9, 30, 0);
    eq(alarm_seconds_until(&sun, &n), WEEK - 30 * MIN, "Sunday alarm seen Sunday 09:30");

    alarm_t sat = mk(23, 30, ALARM_SAT);
    n = at(0, 0, 0, 0);   /* Sunday 00:00 -> Saturday 23:30 is 6 d 23.5 h */
    eq(alarm_seconds_until(&sat, &n), 6 * DAY + 23 * HOUR + 30 * MIN, "Saturday 23:30 seen Sunday midnight");
}

static void test_multi_day(void)
{
    printf("weekday and weekend sets\n");
    alarm_t work = mk(6, 45, ALARM_WEEKDAYS);

    /* Friday 07:00 -> past today, next set day is Monday: 3 d - 15 min. */
    alarm_now_t n = at(5, 7, 0, 0);
    eq(alarm_seconds_until(&work, &n), 3 * DAY - 15 * MIN, "weekdays alarm on Friday morning");

    /* Saturday noon -> Monday 06:45. */
    n = at(6, 12, 0, 0);
    eq(alarm_seconds_until(&work, &n), 2 * DAY - 5 * HOUR - 15 * MIN, "weekdays alarm on Saturday noon");

    /* Wednesday 06:00 -> 45 min later the same day. */
    n = at(3, 6, 0, 0);
    eq(alarm_seconds_until(&work, &n), 45 * MIN, "weekdays alarm midweek, still ahead");

    alarm_t wend = mk(10, 0, ALARM_WEEKENDS);
    n = at(1, 10, 0, 0);   /* Monday 10:00 -> Saturday 10:00 = 5 days */
    eq(alarm_seconds_until(&wend, &n), 5 * DAY, "weekend alarm on Monday");
    n = at(0, 11, 0, 0);   /* Sunday 11:00 -> Saturday 10:00 = 6 d - 1 h */
    eq(alarm_seconds_until(&wend, &n), 6 * DAY - HOUR, "weekend alarm Sunday after it rang");

    alarm_t every = mk(8, 0, ALARM_EVERY_DAY);
    n = at(4, 8, 0, 1);
    eq(alarm_seconds_until(&every, &n), DAY - 1, "every-day alarm one second late");
    n = at(4, 7, 59, 59);
    eq(alarm_seconds_until(&every, &n), 1, "every-day alarm one second early");
}

static void test_disabled_and_bad(void)
{
    printf("disabled and malformed records\n");
    alarm_now_t n = at(3, 6, 0, 0);

    alarm_t off = mk(7, 0, 0);
    off.enabled = false;
    eq(alarm_seconds_until(&off, &n), -1, "a disabled alarm never rings");

    alarm_t bad = mk(24, 0, 0);
    eq(alarm_seconds_until(&bad, &n), -1, "hour 24 is rejected");
    bad = mk(7, 60, 0);
    eq(alarm_seconds_until(&bad, &n), -1, "minute 60 is rejected");

    eq(alarm_seconds_until(NULL, &n), -1, "null alarm");
    alarm_t ok = mk(7, 0, 0);
    eq(alarm_seconds_until(&ok, NULL), -1, "null clock");

    alarm_now_t badday = at(9, 6, 0, 0);
    eq(alarm_seconds_until(&ok, &badday), -1, "weekday 9 is rejected");
}

static void test_next_due(void)
{
    printf("soonest of several\n");
    alarm_t list[4];
    list[0] = mk(9, 0, 0);            /* one-shot 09:00        */
    list[1] = mk(7, 30, 0);           /* one-shot 07:30 — soonest */
    list[2] = mk(6, 0, 0);            /* one-shot 06:00 — already gone today */
    list[3] = mk(8, 0, ALARM_MON);    /* Monday only            */
    list[3].enabled = false;          /* ...and switched off    */

    alarm_now_t n = at(1, 6, 30, 0);  /* Monday 06:30 */
    int which = -99;
    eq(alarm_next_due(list, 4, &n, &which), HOUR, "07:30 is the soonest");
    CHECK(which == 1, "and it reports index 1");

    /* Ties resolve to the lower index, every time. */
    alarm_t tie[2];
    tie[0] = mk(7, 0, 0);
    tie[1] = mk(7, 0, 0);
    n = at(1, 6, 0, 0);
    eq(alarm_next_due(tie, 2, &n, &which), HOUR, "a tie still returns the time");
    CHECK(which == 0, "a tie picks the lower index");

    /* Nothing enabled at all. */
    alarm_t none[2];
    none[0] = mk(7, 0, 0);
    none[0].enabled = false;
    none[1] = mk(8, 0, 0);
    none[1].enabled = false;
    eq(alarm_next_due(none, 2, &n, &which), -1, "nothing enabled is nothing due");
    CHECK(which == -1, "and no index");

    eq(alarm_next_due(NULL, 3, &n, &which), -1, "null list");
    eq(alarm_next_due(list, 0, &n, &which), -1, "empty list");
}

static void test_snooze(void)
{
    printf("snooze\n");
    eq(alarm_snooze_seconds(9), 9 * MIN, "9 minutes");
    eq(alarm_snooze_seconds(0), MIN, "0 is clamped up to 1 minute");
    eq(alarm_snooze_seconds(-5), MIN, "negative is clamped up");
    eq(alarm_snooze_seconds(600), 60 * MIN, "clamped down to an hour");
}

/* The service recomputes the moment it fires. Walk a repeating alarm around a
 * whole week that way and check it lands on each of its days exactly once —
 * this is the loop that a zero-second answer would turn infinite. */
static void test_no_refire_loop(void)
{
    printf("firing then recomputing does not loop\n");
    alarm_t a = mk(7, 0, ALARM_MON | ALARM_WED | ALARM_FRI);
    alarm_now_t n = at(0, 0, 0, 0);      /* Sunday midnight */

    int64_t clock = 0;                    /* seconds since Sunday 00:00 */
    int rings = 0;
    for (int i = 0; i < 10; i++) {
        int32_t s = alarm_seconds_until(&a, &n);
        CHECK(s > 0, "every step is strictly in the future");
        if (s <= 0) {
            break;
        }
        clock += s;
        if (clock > WEEK) {
            break;
        }
        rings++;
        /* Advance the wall clock to the moment it rang. */
        int64_t tod = clock % DAY;
        n.wday = (int)((clock / DAY) % 7);
        n.hour = (int)(tod / HOUR);
        n.minute = (int)((tod % HOUR) / MIN);
        n.second = (int)(tod % MIN);
        CHECK(n.hour == 7 && n.minute == 0, "it rings at 07:00 and nowhere else");
    }
    eq(rings, 3, "Mon/Wed/Fri rings exactly three times in a week");
}

int main(void)
{
    test_one_shot();
    test_repeat_same_day();
    test_week_wrap();
    test_multi_day();
    test_disabled_and_bad();
    test_next_due();
    test_snooze();
    test_no_refire_loop();

    if (fails) {
        printf("\n%d alarm scheduler test(s) failed.\n", fails);
        return 1;
    }
    printf("\nAll alarm scheduler tests passed.\n");
    return 0;
}
