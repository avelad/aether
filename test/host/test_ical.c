/*
 * VEVENT, against files written by hand from RFC 5545 and from what real
 * exporters emit. Every expectation was worked out from the specification and
 * from a paper calendar, never by running the parser and writing down what it
 * said.
 *
 * The recurrence dates below were counted by hand off August 2026, whose 5th
 * is a Wednesday.
 */
/* setenv and tzset are POSIX; run.sh builds with -std=c11. */
#define _POSIX_C_SOURCE 200809L
#include "ical.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>

static int fails;

static void check(bool ok, const char *what)
{
    if (!ok) {
        printf("  FAIL %s\n", what);
        fails++;
    } else {
        printf("  %s\n", what);
    }
}

static void eq(const char *got, const char *want, const char *what)
{
    if (strcmp(got, want) != 0) {
        printf("  FAIL %s\n       got  \"%s\"\n       want \"%s\"\n", what, got, want);
        fails++;
    } else {
        printf("  %s\n", what);
    }
}

static bool on(const ical_event_t *e, int y, int m, int d)
{
    return ical_occurs_on(e, y, m, d, NULL);
}

/* --- the ordinary event --------------------------------------------------- */

static void test_basic(void)
{
    static const char *F =
        "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//Test//EN\r\n"
        "BEGIN:VEVENT\r\n"
        "UID:abc-123\r\n"
        "DTSTART:20260805T093000\r\n"
        "DTEND:20260805T110000\r\n"
        "SUMMARY:Revisión trimestral\r\n"
        "LOCATION:Sala 2\r\n"
        "DESCRIPTION:Llevar el informe\r\n"
        "END:VEVENT\r\nEND:VCALENDAR\r\n";

    ical_event_t e[4];
    check(ical_parse(F, strlen(F), e, 4) == 1, "one event in, one out");
    eq(e[0].summary, "Revisión trimestral", "SUMMARY, accents intact");
    eq(e[0].location, "Sala 2", "LOCATION");
    eq(e[0].uid, "abc-123", "UID is kept, not regenerated");
    check(!e[0].all_day, "a timed event is not all-day");
    check(e[0].start.hour == 9 && e[0].start.minute == 30, "starts at 09:30");
    check(e[0].end.hour == 11 && e[0].end.minute == 0, "ends at 11:00");
    check(ical_minute_of_day(&e[0].start) == 570, "570 minutes past midnight");
    check(on(&e[0], 2026, 8, 5), "falls on its day");
    check(!on(&e[0], 2026, 8, 6), "and not on the next");
}

/* --- the exclusive end date, which catches everyone ----------------------- */

static void test_all_day_end_is_exclusive(void)
{
    /* RFC 5545 3.6.1: for a DATE value, DTEND is the day AFTER the last one.
     * A single all-day event on the 5th is written 0805/0806. */
    static const char *F =
        "BEGIN:VEVENT\r\nUID:x\r\nDTSTART;VALUE=DATE:20260805\r\n"
        "DTEND;VALUE=DATE:20260806\r\nSUMMARY:Festivo\r\nEND:VEVENT\r\n";
    ical_event_t e[1];
    check(ical_parse(F, strlen(F), e, 1) == 1, "all-day event parses");
    check(e[0].all_day, "and knows it is all-day");
    check(on(&e[0], 2026, 8, 5), "covers the 5th");
    check(!on(&e[0], 2026, 8, 6), "and NOT the 6th — the end date is exclusive");

    /* Three days, 5th to 7th, is written 0805/0808. */
    static const char *G =
        "BEGIN:VEVENT\r\nUID:y\r\nDTSTART;VALUE=DATE:20260805\r\n"
        "DTEND;VALUE=DATE:20260808\r\nSUMMARY:Vacaciones\r\nEND:VEVENT\r\n";
    ical_event_t g[1];
    check(ical_parse(G, strlen(G), g, 1) == 1, "multi-day event parses");
    check(on(&g[0], 2026, 8, 5) && on(&g[0], 2026, 8, 6) && on(&g[0], 2026, 8, 7),
        "covers the 5th, 6th and 7th");
    check(!on(&g[0], 2026, 8, 8), "and stops before the 8th");

    /* And it goes back out exclusive, or every other reader is off by a day. */
    char out[1024];
    check(ical_emit(&g[0], out, sizeof out) > 0, "it emits");
    check(strstr(out, "DTEND;VALUE=DATE:20260808") != NULL, "…with the end date exclusive again");
}

/* --- recurrence ----------------------------------------------------------- */

static void test_weekly(void)
{
    /* Every Monday, Wednesday and Friday. August 2026: the 5th is a Wednesday,
     * so 7th Fri, 10th Mon, 12th Wed follow; the 6th and 8th do not. */
    static const char *F =
        "BEGIN:VEVENT\r\nUID:sw\r\nDTSTART:20260805T180000\r\nDTEND:20260805T190000\r\n"
        "RRULE:FREQ=WEEKLY;BYDAY=MO,WE,FR\r\nSUMMARY:Natación\r\nEND:VEVENT\r\n";
    ical_event_t e[1];
    check(ical_parse(F, strlen(F), e, 1) == 1, "weekly event parses");
    check(!e[0].rrule.opaque, "the rule is understood");
    check(on(&e[0], 2026, 8, 5), "Wed 5 — the first one");
    check(on(&e[0], 2026, 8, 7), "Fri 7");
    check(on(&e[0], 2026, 8, 10), "Mon 10");
    check(on(&e[0], 2026, 8, 12), "Wed 12");
    check(!on(&e[0], 2026, 8, 6), "not Thu 6");
    check(!on(&e[0], 2026, 8, 8), "not Sat 8");
    check(!on(&e[0], 2026, 8, 4), "and nothing before it started");

    ical_dt_t o;
    check(ical_occurs_on(&e[0], 2026, 8, 10, &o) && o.hour == 18 && o.day == 10,
        "an occurrence carries the start's time and its own date");
}

static void test_interval_and_count(void)
{
    /* Every other week from Wed 5 Aug: 5th, 19th, 2 Sep — three in all. */
    static const char *F =
        "BEGIN:VEVENT\r\nUID:iv\r\nDTSTART:20260805T090000\r\n"
        "RRULE:FREQ=WEEKLY;INTERVAL=2;COUNT=3\r\nSUMMARY:Quincenal\r\nEND:VEVENT\r\n";
    ical_event_t e[1];
    check(ical_parse(F, strlen(F), e, 1) == 1, "fortnightly event parses");
    check(on(&e[0], 2026, 8, 5), "5 Aug");
    check(!on(&e[0], 2026, 8, 12), "not 12 Aug — that is the off week");
    check(on(&e[0], 2026, 8, 19), "19 Aug");
    check(on(&e[0], 2026, 9, 2), "2 Sep, the third");
    check(!on(&e[0], 2026, 9, 16), "and no fourth — COUNT=3 stops it");
}

static void test_monthly_yearly_until(void)
{
    static const char *M =
        "BEGIN:VEVENT\r\nUID:m\r\nDTSTART:20260805T090000\r\n"
        "RRULE:FREQ=MONTHLY;UNTIL=20261105T090000\r\nSUMMARY:Mensual\r\nEND:VEVENT\r\n";
    ical_event_t e[1];
    check(ical_parse(M, strlen(M), e, 1) == 1, "monthly event parses");
    check(on(&e[0], 2026, 9, 5) && on(&e[0], 2026, 10, 5), "the 5th of each month");
    check(on(&e[0], 2026, 11, 5), "up to and including the UNTIL date");
    check(!on(&e[0], 2026, 12, 5), "and not past it");
    check(!on(&e[0], 2026, 9, 6), "and not on the wrong day of the month");

    static const char *Y =
        "BEGIN:VEVENT\r\nUID:y\r\nDTSTART;VALUE=DATE:20260805\r\n"
        "DTEND;VALUE=DATE:20260806\r\nRRULE:FREQ=YEARLY\r\nSUMMARY:Aniversario\r\n"
        "END:VEVENT\r\n";
    ical_event_t g[1];
    check(ical_parse(Y, strlen(Y), g, 1) == 1, "yearly event parses");
    check(on(&g[0], 2027, 8, 5) && on(&g[0], 2035, 8, 5), "every year after");
    check(!on(&g[0], 2027, 8, 6), "on its date only");
    check(ical_last_day(&g[0]) == 0, "an unbounded rule has no last day");
}

static void test_exdate(void)
{
    /* Deleting one occurrence of a series must not delete the series. */
    static const char *F =
        "BEGIN:VEVENT\r\nUID:ex\r\nDTSTART:20260805T090000\r\n"
        "RRULE:FREQ=DAILY\r\nEXDATE:20260807T090000,20260809T090000\r\n"
        "SUMMARY:Diario\r\nEND:VEVENT\r\n";
    ical_event_t e[1];
    check(ical_parse(F, strlen(F), e, 1) == 1, "daily event with exceptions parses");
    check(e[0].nexdate == 2, "both exceptions read");
    check(on(&e[0], 2026, 8, 6) && on(&e[0], 2026, 8, 8), "the other days stand");
    check(!on(&e[0], 2026, 8, 7), "the 7th is excluded");
    check(!on(&e[0], 2026, 8, 9), "and so is the 9th");
}

static void test_opaque_rule_is_kept_not_guessed(void)
{
    /* "The third Monday of the month" is a rule this build does not implement.
     * Treating BYDAY=3MO as "every Monday" would put the event on four days it
     * is not on, so it must be carried and shown once instead. */
    static const char *F =
        "BEGIN:VEVENT\r\nUID:op\r\nDTSTART:20260817T090000\r\n"
        "RRULE:FREQ=MONTHLY;BYDAY=3MO\r\nSUMMARY:Junta\r\nEND:VEVENT\r\n";
    ical_event_t e[1];
    check(ical_parse(F, strlen(F), e, 1) == 1, "an unsupported rule still parses");
    check(e[0].rrule.opaque, "and is marked as not understood");
    check(on(&e[0], 2026, 8, 17), "the event shows on its own start date");
    check(!on(&e[0], 2026, 8, 24), "and NOT on every Monday");
    check(!on(&e[0], 2026, 9, 21), "nor on next month's third Monday");

    char out[1024];
    check(ical_emit(&e[0], out, sizeof out) > 0, "it emits");
    check(strstr(out, "RRULE:FREQ=MONTHLY;BYDAY=3MO") != NULL, "…with the original rule kept verbatim");
    /* And exactly once — not the original plus one we invented. */
    const char *first = strstr(out, "RRULE");
    check(first && !strstr(first + 5, "RRULE"), "and only once");

    static const char *S =
        "BEGIN:VEVENT\r\nUID:sp\r\nDTSTART:20260805T090000\r\n"
        "RRULE:FREQ=MONTHLY;BYSETPOS=-1;BYDAY=FR\r\nSUMMARY:Última\r\nEND:VEVENT\r\n";
    ical_event_t g[1];
    check(ical_parse(S, strlen(S), g, 1) == 1, "BYSETPOS parses");
    check(g[0].rrule.opaque, "and is refused rather than approximated");
}

/* --- alarms --------------------------------------------------------------- */

static void test_alarm(void)
{
    static const char *F =
        "BEGIN:VEVENT\r\nUID:al\r\nDTSTART:20260805T093000\r\nSUMMARY:Cita\r\n"
        "BEGIN:VALARM\r\nACTION:DISPLAY\r\nTRIGGER:-PT15M\r\n"
        "DESCRIPTION:Cita\r\nEND:VALARM\r\nEND:VEVENT\r\n";
    ical_event_t e[1];
    check(ical_parse(F, strlen(F), e, 1) == 1, "event with an alarm parses");
    check(e[0].alarm_min == 15, "-PT15M is fifteen minutes before");

    /* The other shapes a trigger takes. */
    static const struct {
        const char *trig;
        int mins;
    } T[] = {
        {"-PT1H", 60},
        {"-P1D", 1440},
        {"-P4W", 40320},
        {"-PT2H30M", 150},
        {"-PT0M", 0},
    };
    for (unsigned i = 0; i < sizeof T / sizeof T[0]; i++) {
        char f[256];
        snprintf(f, sizeof f,
            "BEGIN:VEVENT\r\nUID:t\r\nDTSTART:20260805T093000\r\nSUMMARY:s\r\n"
            "BEGIN:VALARM\r\nTRIGGER:%s\r\nEND:VALARM\r\nEND:VEVENT\r\n",
            T[i].trig);
        ical_event_t g[1];
        ical_parse(f, strlen(f), g, 1);
        char msg[64];
        snprintf(msg, sizeof msg, "%s is %d minutes", T[i].trig, T[i].mins);
        check(g[0].alarm_min == T[i].mins, msg);
    }

    /* An event with no VALARM has no reminder, which is not the same as one
     * set to zero minutes. */
    static const char *N = "BEGIN:VEVENT\r\nUID:n\r\nDTSTART:20260805T093000\r\nSUMMARY:s\r\nEND:VEVENT\r\n";
    ical_event_t n[1];
    ical_parse(N, strlen(N), n, 1);
    check(n[0].alarm_min == -1, "no VALARM is no reminder, not zero");
}

/* --- round trip ----------------------------------------------------------- */

static void test_round_trip(void)
{
    static const char *F =
        "BEGIN:VEVENT\r\nUID:rt\r\nDTSTART:20260805T093000\r\nDTEND:20260805T110000\r\n"
        "SUMMARY:Con; punto y coma\r\nLOCATION:Sala 2\r\n"
        "RRULE:FREQ=WEEKLY;BYDAY=MO,WE\r\n"
        "CATEGORIES:TRABAJO\r\nX-MI-CAMPO:algo\r\n"
        "BEGIN:VALARM\r\nTRIGGER:-PT10M\r\nEND:VALARM\r\nEND:VEVENT\r\n";
    ical_event_t e[1];
    check(ical_parse(F, strlen(F), e, 1) == 1, "the rich event parses");

    char out[2048];
    size_t n = ical_emit(&e[0], out, sizeof out);
    check(n > 0, "and emits");
    check(strstr(out, "SUMMARY:Con\\; punto y coma") != NULL,
        "a semicolon in a summary is escaped on the way out");
    check(strstr(out, "CATEGORIES:TRABAJO") != NULL, "an unmodelled property survives");
    check(strstr(out, "X-MI-CAMPO:algo") != NULL, "and so does an X- one");
    check(strstr(out, "RRULE:FREQ=WEEKLY;BYDAY=MO,WE") != NULL, "the rule comes back");
    check(strstr(out, "TRIGGER:-PT10M") != NULL, "and the alarm");

    ical_event_t again[1];
    check(ical_parse(out, n, again, 1) == 1, "the emitted event re-parses");
    eq(again[0].summary, "Con; punto y coma", "…to the same summary");
    check(again[0].alarm_min == 10, "…the same reminder");
    check(again[0].rrule.byday == e[0].rrule.byday, "…and the same days");
}

static void test_calendar_wrapper(void)
{
    ical_event_t v[2];
    memset(v, 0, sizeof v);
    for (int i = 0; i < 2; i++) {
        v[i].start = (ical_dt_t){2026, 8, (int8_t)(5 + i), 9, 0};
        v[i].end = v[i].start;
        v[i].alarm_min = -1;
        snprintf(v[i].summary, ICAL_SUMMARY_MAX, "Evento %d", i + 1);
        ical_make_uid(&v[i], (unsigned)i);
    }
    char out[4096];
    size_t n = ical_emit_all(v, 2, out, sizeof out);
    check(n > 0, "a whole calendar emits");
    check(strncmp(out, "BEGIN:VCALENDAR", 15) == 0, "starts with the wrapper");
    check(strstr(out, "END:VCALENDAR") != NULL, "and closes it");

    ical_event_t back[4];
    check(ical_parse(out, n, back, 4) == 2, "and reads back as two events");
    check(strcmp(v[0].uid, v[1].uid) != 0, "two events get two ids");
}

/* --- UTC ------------------------------------------------------------------ */

/* A trailing Z is UTC, and what the device shows is local time in its own zone
 * -- with summer time decided per date, not once. Expectations from the EU rule
 * itself (CET+1, CEST+2, change at 01:00 UTC on the last Sunday of October,
 * which in 2026 is the 25th), not from this code. */
static ical_dt_t utc_start(const char *dtstart)
{
    char text[160];
    snprintf(text, sizeof text, "BEGIN:VEVENT\r\nSUMMARY:x\r\nDTSTART:%s\r\nEND:VEVENT\r\n", dtstart);
    ical_event_t e;
    ical_dt_t none = {0};
    return ical_parse(text, strlen(text), &e, 1) == 1 ? e.start : none;
}

static void test_utc_is_read_as_local_time(void)
{
    setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
    tzset();
    ical_dt_t d = utc_start("20261010T100000Z");
    check(d.day == 10 && d.hour == 12 && d.minute == 0, "summer: 10:00Z is 12:00 in Madrid");
    d = utc_start("20261210T100000Z");
    check(d.day == 10 && d.hour == 11, "winter: 10:00Z is 11:00 in Madrid");
    d = utc_start("20261025T005900Z");
    check(d.hour == 2 && d.minute == 59, "a minute before the change is still summer time");
    d = utc_start("20261025T010000Z");
    check(d.hour == 2 && d.minute == 0, "at 01:00Z the clocks go back to 02:00");
    d = utc_start("20261231T233000Z");
    check(d.year == 2027 && d.month == 1 && d.day == 1 && d.hour == 0 && d.minute == 30,
        "UTC late on New Year's Eve is local New Year's Day");
    d = utc_start("20261010T100000");
    check(d.hour == 10, "without the Z it is local already and left alone");
    setenv("TZ", "UTC0", 1);
    tzset();
}

/* --- robustness ----------------------------------------------------------- */

static void test_malformed(void)
{
    ical_event_t e[4];
    check(ical_parse("", 0, e, 4) == 0, "empty input is no events");
    check(ical_parse("hello\r\n", 7, e, 4) == 0, "prose is no events");

    static const char *NOSTART = "BEGIN:VEVENT\r\nUID:x\r\nSUMMARY:Sin fecha\r\nEND:VEVENT\r\n";
    check(ical_parse(NOSTART, strlen(NOSTART), e, 4) == 0, "an event with no start is not an event");

    static const char *BADDATE =
        "BEGIN:VEVENT\r\nUID:x\r\nDTSTART:20260231T090000\r\nSUMMARY:s\r\nEND:VEVENT\r\n";
    check(ical_parse(BADDATE, strlen(BADDATE), e, 4) == 0, "the 31st of February is not a date");

    static const char *CUT = "BEGIN:VEVENT\r\nDTSTART:20260805T090000\r\n";
    check(ical_parse(CUT, strlen(CUT), e, 4) == 0, "an unterminated event is not counted");
}

static void test_folding(void)
{
    /* RFC 5545 folds exactly as vCard does, and exporters fold long
     * descriptions constantly. */
    static const char *F =
        "BEGIN:VEVENT\r\nUID:f\r\nDTSTART:20260805T090000\r\n"
        "DESCRIPTION:Esta descripción es lo bastante larga como para que el ex\r\n"
        " portador la parta en dos líneas.\r\n"
        "SUMMARY:Larga\r\nEND:VEVENT\r\n";
    ical_event_t e[1];
    check(ical_parse(F, strlen(F), e, 1) == 1, "folded event parses");
    eq(e[0].description,
        "Esta descripción es lo bastante larga como para que el exportador la "
        "parta en dos líneas.",
        "folding rejoins and eats exactly one space");
}

static void test_last_day(void)
{
    /* What a prune leans on: a series still running is not past, whenever it
     * started. */
    static const char *FOREVER =
        "BEGIN:VEVENT\r\nUID:a\r\nDTSTART:20190101T090000\r\n"
        "RRULE:FREQ=WEEKLY\r\nSUMMARY:Sigue\r\nEND:VEVENT\r\n";
    ical_event_t e[1];
    ical_parse(FOREVER, strlen(FOREVER), e, 1);
    check(ical_last_day(&e[0]) == 0, "an endless series has no last day");

    static const char *ENDED =
        "BEGIN:VEVENT\r\nUID:b\r\nDTSTART:20190101T090000\r\nDTEND:20190101T100000\r\n"
        "SUMMARY:Terminó\r\nEND:VEVENT\r\n";
    ical_event_t g[1];
    ical_parse(ENDED, strlen(ENDED), g, 1);
    ical_dt_t d = {2019, 1, 1, 0, 0};
    check(ical_last_day(&g[0]) == ical_day_number(&d), "a one-off ends on its day");
}

static void test_day_number_matches_a_paper_calendar(void)
{
    /* The epoch, and two dates checked against a calendar rather than against
     * this code. 1970-01-01 is day 0; 2026-08-05 is 20671 days later. */
    ical_dt_t epoch = {1970, 1, 1, 0, 0};
    check(ical_day_number(&epoch) == 0, "1970-01-01 is day zero");
    ical_dt_t leapday = {2000, 2, 29, 0, 0};
    ical_dt_t mar = {2000, 3, 1, 0, 0};
    check(ical_day_number(&mar) - ical_day_number(&leapday) == 1, "2000 had a 29th of February");
    ical_dt_t a = {2026, 1, 1, 0, 0}, b = {2027, 1, 1, 0, 0};
    check(ical_day_number(&b) - ical_day_number(&a) == 365, "2026 is not a leap year");
}

int main(void)
{
    printf("ical host tests\n");
    test_basic();
    test_all_day_end_is_exclusive();
    test_weekly();
    test_interval_and_count();
    test_monthly_yearly_until();
    test_exdate();
    test_opaque_rule_is_kept_not_guessed();
    test_alarm();
    test_round_trip();
    test_calendar_wrapper();
    test_utc_is_read_as_local_time();
    test_malformed();
    test_folding();
    test_last_day();
    test_day_number_matches_a_paper_calendar();

    if (fails) {
        printf("ical: %d FAILED\n", fails);
        return 1;
    }
    printf("ical: all pass\n");
    return 0;
}
