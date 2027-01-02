/* The calendar's reminders against a clock that advances a minute at a time.
 * Every expected moment is the event's time minus its alert, worked out by hand. */
#include <stdio.h>
#include <string.h>

#include "cal_remind.h"

static int s_failed;
static char s_log[2048];
static long s_now;

static void check(bool ok, const char *what)
{
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    s_failed += !ok;
}

static long at(int y, int m, int d, int hour, int min)
{
    const ical_dt_t t = {(int16_t)y, (int8_t)m, (int8_t)d, 0, 0};
    return ical_day_number(&t) * 1440 + hour * 60 + min;
}

static ical_event_t event(const char *uid, int m, int d, int hour, int min, int alarm)
{
    ical_event_t e;
    memset(&e, 0, sizeof e);
    snprintf(e.uid, sizeof e.uid, "%s", uid);
    e.start = (ical_dt_t){2027, (int8_t)m, (int8_t)d, (int8_t)hour, (int8_t)min};
    e.alarm_min = alarm;
    return e;
}

static int s_first; /* the day the clock started, to name days 0, 1, 2... */

static void say(const cal_reminder_t *r)
{
    if (!r->fresh) {
        return;
    }
    const size_t n = strlen(s_log);
    snprintf(s_log + n, sizeof s_log - n, "%s:%ld/%02ld:%02ld/%d/%d ", r->event->uid, s_now / 1440 - s_first,
        s_now % 1440 / 60, s_now % 60, r->minutes, r->days);
}

/* uid : day it was said / time / minutes to go / days to go */
static const char *run(const ical_event_t *e, int n, long from, long to)
{
    static cal_remind_t s;
    memset(&s, 0, sizeof s);
    s_log[0] = '\0';
    s_first = (int)(from / 1440);
    for (s_now = from; s_now <= to; s_now++) {
        cal_remind_step(&s, e, n, s_now, say);
    }
    return s_log;
}

static int s_changes;
static int s_seen[16];
static void count_changes(const cal_reminder_t *r)
{
    if (s_changes < 16) {
        s_seen[s_changes] = r->minutes;
    }
    s_changes++;
}

int main(void)
{
    const long jan1 = at(2027, 1, 1, 0, 0);
    const long jan4 = at(2027, 1, 4, 0, 0);
    ical_event_t e[20];

    e[0] = event("a", 1, 2, 10, 0, 1440);
    check(!strcmp(run(e, 1, jan1, jan4), "a:0/10:00/1440/1 "), "one day before: the day before, at the same time");
    e[0] = event("a", 1, 2, 10, 0, 15);
    check(!strcmp(run(e, 1, jan1, jan4), "a:1/09:45/15/0 "), "fifteen minutes before");
    e[0] = event("a", 1, 2, 10, 0, 0);
    check(!strcmp(run(e, 1, jan1, jan4), "a:1/10:00/0/0 "), "at the time");
    e[0] = event("a", 1, 2, 0, 30, 60);
    check(!strcmp(run(e, 1, jan1, jan4), "a:0/23:30/60/1 "), "one hour before, across midnight");

    e[0] = event("a", 1, 1, 10, 0, 0);
    e[1] = event("b", 1, 1, 10, 15, 0);
    check(!strcmp(run(e, 2, jan1, jan4), "a:0/10:00/0/0 b:0/10:15/0/0 "), "one showing does not hold back the next");
    e[1] = event("b", 1, 1, 10, 0, 0);
    check(!strcmp(run(e, 2, jan1, jan4), "a:0/10:00/0/0 b:0/10:00/0/0 "), "two at the same time");

    e[0] = event("a", 3, 1, 9, 0, 40320); /* four weeks before 1 March is 1 February */
    check(!strcmp(run(e, 1, at(2027, 1, 31, 0, 0), at(2027, 3, 2, 0, 0)), "a:1/09:00/40320/28 "), "four weeks before");

    e[0] = event("a", 1, 1, 10, 0, 1440);
    e[0].rrule.freq = ICAL_FREQ_DAILY;
    e[0].rrule.interval = 1;
    check(!strcmp(run(e, 1, jan1, at(2027, 1, 2, 23, 59)), "a:0/10:00/1440/1 a:1/10:00/1440/1 "),
        "a daily event, each occurrence once");

    e[0] = event("a", 1, 1, 10, 0, 0);
    check(!strcmp(run(e, 1, at(2027, 1, 1, 11, 0), jan4), "a:0/11:00/-60/0 "), "switched on an hour late: still said");
    check(!strcmp(run(e, 1, at(2027, 1, 1, 11, 1), jan4), ""), "a minute later than that: not said");
    e[0] = event("a", 1, 1, 23, 50, 0);
    check(!strcmp(run(e, 1, at(2027, 1, 2, 0, 20), jan4), "a:0/00:20/-30/-1 "), "late, across midnight");

    e[0] = event("a", 1, 1, 10, 0, 5);
    e[0].all_day = true;
    e[1] = event("b", 1, 1, 10, 0, -1);
    check(!strcmp(run(e, 2, jan1, jan4), ""), "all day, or with no alert: nothing");

    /* The words: 1440 (tomorrow), past midnight (today), 60, 30, 10, 1, -1. */
    static cal_remind_t s;
    e[0] = event("a", 1, 2, 10, 0, 1440);
    for (long t = jan1; t < jan4; t++) {
        cal_remind_step(&s, e, 1, t, count_changes);
    }
    static const int WANT[] = {1440, 600, 60, 30, 10, 1, -1};
    check(s_changes == 7 && !memcmp(s_seen, WANT, sizeof WANT), "the words change seven times over a whole day");

    for (int i = 0; i < 20; i++) {
        char uid[8];
        snprintf(uid, sizeof uid, "e%d", i);
        e[i] = event(uid, 1, 1, 10, 0, 0);
    }
    run(e, 20, jan1, jan4);
    int said = 0;
    for (const char *p = s_log; (p = strchr(p, ' ')); p++) {
        said++;
    }
    check(said == CAL_REMIND_MAX, "more than can show at once: as many as fit, and no more");

    printf("%s\n", s_failed ? "FAILED" : "all reminders on time");
    return s_failed != 0;
}
