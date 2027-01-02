/*
 * Reading and writing VEVENT.
 *
 * The line format is dirfmt's. What is here is what iCalendar adds on top:
 *
 *   - DTSTART/DTEND in three shapes. `20260805T093000` is local, the same
 *     string with a trailing `Z` is UTC, and `VALUE=DATE:20260805` is an
 *     all-day event. The three mean different things and reading one as
 *     another moves an appointment by hours or by a day.
 *   - DTEND on an all-day event is EXCLUSIVE. A one-day event on the 5th is
 *     written DTSTART;VALUE=DATE:20260805 / DTEND;VALUE=DATE:20260806, and
 *     reading that literally puts it on two days. Stored inclusive here.
 *   - RRULE, of which this expands a subset and refuses to guess at the rest.
 *   - VALARM as a nested block, whose TRIGGER is a duration like -PT15M.
 */
/* localtime_r and the TZ it reads are POSIX; the host tests build with -std=c11. */
#define _POSIX_C_SOURCE 200809L
#include "ical.h"

#include "dirfmt.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* --- dates ---------------------------------------------------------------- */

static bool leap(int y)
{
    return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

static int days_in_month(int y, int m)
{
    static const int D[13] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) {
        return 0;
    }
    return (m == 2 && leap(y)) ? 29 : D[m];
}

/* Howard Hinnant's days_from_civil. The same algorithm cal_dates uses, so the
 * two agree on what day number a date is -- they are compared against each
 * other constantly and a one-day disagreement would be invisible until an
 * event landed on the wrong square. */
long ical_day_number(const ical_dt_t *d)
{
    if (!d || !d->year) {
        return 0;
    }
    int y = d->year;
    unsigned m = (unsigned)d->month;
    unsigned dd = (unsigned)d->day;
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + dd - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (long)era * 146097 + (long)doe - 719468;
}

static void from_day_number(long z, ical_dt_t *out)
{
    z += 719468;
    const long era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = (unsigned)(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const long y = (long)yoe + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    const unsigned d = doy - (153 * mp + 2) / 5 + 1;
    const unsigned m = mp + (mp < 10 ? 3 : -9);
    out->year = (int16_t)(y + (m <= 2));
    out->month = (int8_t)m;
    out->day = (int8_t)d;
}

/* 0 = Monday … 6 = Sunday, matching cal_dates. */
static int weekday(const ical_dt_t *d)
{
    long n = ical_day_number(d);
    /* 1970-01-01 was a Thursday, which is 3 in this numbering. */
    int w = (int)((n % 7 + 7) % 7);
    return (w + 3) % 7;
}

int ical_minute_of_day(const ical_dt_t *d)
{
    return d ? d->hour * 60 + d->minute : 0;
}

/* --- parsing dates -------------------------------------------------------- */

/* UTC to local, in the zone the system runs in (os_time sets TZ to a POSIX
 * rule) and decided per date, so summer time is right on either side of the
 * change. A fixed offset would be an hour wrong for half the year, and reading
 * UTC as local puts an event from a code or a .ics two hours early in Spanish
 * summer. */
static void utc_to_local(ical_dt_t *d)
{
    const time_t t = (time_t)ical_day_number(d) * 86400 + (time_t)d->hour * 3600 + (time_t)d->minute * 60;
    struct tm tm;
    if (!localtime_r(&t, &tm)) {
        return;
    }
    d->year = (int16_t)(tm.tm_year + 1900);
    d->month = (int8_t)(tm.tm_mon + 1);
    d->day = (int8_t)tm.tm_mday;
    d->hour = (int8_t)tm.tm_hour;
    d->minute = (int8_t)tm.tm_min;
}

/* `20260805`, `20260805T093000`, `20260805T073000Z`. Returns false if it is
 * neither, so the property can be kept verbatim instead of half-read. */
static bool parse_dt(const char *v, ical_dt_t *out, bool *is_date)
{
    int y = 0;
    int m = 0;
    int d = 0;
    int hh = 0;
    int mm = 0;
    int ss = 0;
    size_t n = strlen(v);
    if (n < 8) {
        return false;
    }
    if (sscanf(v, "%4d%2d%2d", &y, &m, &d) != 3) {
        return false;
    }
    if (m < 1 || m > 12 || d < 1 || d > days_in_month(y, m)) {
        return false;
    }

    bool dateonly = true;
    if (n >= 15 && (v[8] == 'T' || v[8] == 't')) {
        if (sscanf(v + 9, "%2d%2d%2d", &hh, &mm, &ss) < 2) {
            return false;
        }
        if (hh > 23 || mm > 59) {
            return false;
        }
        dateonly = false;
    }
    out->year = (int16_t)y;
    out->month = (int8_t)m;
    out->day = (int8_t)d;
    out->hour = (int8_t)hh;
    out->minute = (int8_t)mm;
    if (is_date) {
        *is_date = dateonly;
    }

    if (!dateonly && n && (v[n - 1] == 'Z' || v[n - 1] == 'z')) {
        utc_to_local(out);
    }
    return true;
}

/* -PT15M, -PT1H, -P1D — the shapes a TRIGGER really takes. Returns minutes
 * before the start, or -1 when it is not one of them. */
static int parse_trigger(const char *v)
{
    bool before = (*v == '-');
    if (*v == '-' || *v == '+') {
        v++;
    }
    if (*v != 'P' && *v != 'p') {
        return -1;
    }
    v++;
    long total = 0;
    long num = 0;
    bool intime = false, any = false;
    for (; *v; v++) {
        if (*v >= '0' && *v <= '9') {
            num = num * 10 + (*v - '0');
            any = true;
            continue;
        }
        switch (*v) {
        case 'T':
        case 't':
            intime = true;
            break;
        case 'W':
        case 'w':
            total += num * 7 * 24 * 60;
            num = 0;
            break;
        case 'D':
        case 'd':
            total += num * 24 * 60;
            num = 0;
            break;
        case 'H':
        case 'h':
            total += num * 60;
            num = 0;
            break;
        case 'M':
        case 'm':
            if (intime) {
                total += num;
            }
            num = 0;
            break;
        case 'S':
        case 's':
            num = 0;
            break;
        default:
            return -1;
        }
    }
    if (!any) {
        return -1;
    }
    if (!before) {
        return 0;                 /* after the start: treat as "at" */
    }
    if (total > 40320) {
        return -1;          /* four weeks; beyond that is noise */
    }
    return (int)total;
}

/* --- RRULE ---------------------------------------------------------------- */

static const char *DAYS[7] = {"MO", "TU", "WE", "TH", "FR", "SA", "SU"};

static void parse_freq(const char *val, ical_rrule_t *r)
{
    if (dirfmt_ieq(val, "DAILY")) {
        r->freq = ICAL_FREQ_DAILY;
    } else if (dirfmt_ieq(val, "WEEKLY")) {
        r->freq = ICAL_FREQ_WEEKLY;
    } else if (dirfmt_ieq(val, "MONTHLY")) {
        r->freq = ICAL_FREQ_MONTHLY;
    } else if (dirfmt_ieq(val, "YEARLY")) {
        r->freq = ICAL_FREQ_YEARLY;
    } else {
        r->opaque = true; /* SECONDLY, MINUTELY, HOURLY */
    }
}
/* Only a plain list. `3MO` (the third Monday) is a different rule and this
 * does not implement it -- so say so rather than treat it as every Monday,
 * which is four times too many. */
static void parse_byday(const char *val, ical_rrule_t *r)
{
    for (const char *p = val; *p;) {
        if ((*p >= '0' && *p <= '9') || *p == '-' || *p == '+') {
            r->opaque = true;
            return;
        }
        bool hit = false;
        for (int i = 0; i < 7; i++) {
            if (dirfmt_ieq(DAYS[i], (char[3]){p[0], p[1], 0})) {
                r->byday |= (uint8_t)(1u << i);
                hit = true;
            }
        }
        if (!hit) {
            r->opaque = true;
            return;
        }
        p += 2;
        if (*p == ',') {
            p++;
        }
    }
}
static void rrule_part(const char *key, const char *val, ical_rrule_t *r)
{
    if (dirfmt_ieq(key, "FREQ")) {
        parse_freq(val, r);
    } else if (dirfmt_ieq(key, "INTERVAL")) {
        int iv = atoi(val);
        if (iv > 0) {
            r->interval = iv;
        }
    } else if (dirfmt_ieq(key, "COUNT")) {
        r->count = atoi(val);
    } else if (dirfmt_ieq(key, "UNTIL")) {
        if (!parse_dt(val, &r->until, NULL)) {
            r->opaque = true;
        }
    } else if (dirfmt_ieq(key, "BYDAY")) {
        parse_byday(val, r);
    } else {
        /* BYSETPOS, BYMONTHDAY, BYWEEKNO, BYYEARDAY, WKST… */
        r->opaque = true;
    }
}
static void parse_rrule(const char *v, ical_rrule_t *r)
{
    memset(r, 0, sizeof *r);
    r->interval = 1;

    char buf[256];
    snprintf(buf, sizeof buf, "%s", v);

    for (char *tok = strtok(buf, ";"); tok; tok = strtok(NULL, ";")) {
        char *eq = strchr(tok, '=');
        if (eq) {
            *eq = '\0';
            rrule_part(tok, eq + 1, r);
        }
    }
    if (r->freq == ICAL_FREQ_NONE) {
        r->opaque = true;
    }
}

/* --- occurrence ----------------------------------------------------------- */

static bool excluded(const ical_event_t *e, long day)
{
    for (int i = 0; i < e->nexdate; i++) {
        if (ical_day_number(&e->exdate[i]) == day) {
            return true;
        }
    }
    return false;
}

/* How many whole months from a to b, used by the monthly and yearly rules. */
static int months_between(const ical_dt_t *a, int y, int m)
{
    return (y - a->year) * 12 + (m - a->month);
}

/* Which occurrence of the rule starts on day `cand`, from 0; -1 if none does. */
static long occurrence_index(const ical_event_t *e, long cand, long sday, int iv)
{
    ical_dt_t c;
    from_day_number(cand, &c);
    switch (e->rrule.freq) {
    case ICAL_FREQ_DAILY: {
        long diff = cand - sday;
        return diff % iv ? -1 : diff / iv;
    }
    case ICAL_FREQ_WEEKLY: {
        uint8_t mask = e->rrule.byday;
        if (!mask) {
            mask = (uint8_t)(1u << weekday(&e->start));
        }
        if (!(mask & (1u << weekday(&c)))) {
            return -1;
        }
        /* Weeks are counted from the start's own week, so INTERVAL=2
         * means every other week and not every other matching day. */
        long sw = (sday - (weekday(&e->start)));
        long cw = (cand - (weekday(&c)));
        long weeks = (cw - sw) / 7;
        return weeks < 0 || weeks % iv ? -1 : weeks / iv;
    }
    case ICAL_FREQ_MONTHLY: {
        if (c.day != e->start.day) {
            return -1;
        }
        int mb = months_between(&e->start, c.year, c.month);
        return mb < 0 || mb % iv ? -1 : mb / iv;
    }
    case ICAL_FREQ_YEARLY: {
        if (c.day != e->start.day || c.month != e->start.month) {
            return -1;
        }
        int yb = c.year - e->start.year;
        return yb < 0 || yb % iv ? -1 : yb / iv;
    }
    default:
        return -1;
    }
}
bool ical_occurs_on(const ical_event_t *e, int year, int month, int day, ical_dt_t *occurrence)
{
    if (!e || !e->start.year) {
        return false;
    }

    ical_dt_t want = {(int16_t)year, (int8_t)month, (int8_t)day, 0, 0};
    long wday = ical_day_number(&want);
    long sday = ical_day_number(&e->start);
    long eday = e->end.year ? ical_day_number(&e->end) : sday;
    if (eday < sday) {
        eday = sday;
    }
    long span = eday - sday;             /* whole days the event covers */

    /* No usable rule: the event is itself, on its own days. That covers the
     * opaque case too, which is the point -- one showing, not a guess. */
    if (e->rrule.freq == ICAL_FREQ_NONE || e->rrule.opaque) {
        if (wday < sday || wday > eday || excluded(e, wday)) {
            return false;
        }
        if (occurrence) {
            *occurrence = e->start;
        }
        return true;
    }
    if (wday < sday || (e->rrule.until.year && wday > ical_day_number(&e->rrule.until))) {
        return false;
    }

    const int iv = e->rrule.interval > 0 ? e->rrule.interval : 1;
    long first = -1;                     /* day number of this occurrence */
    long index = -1;                     /* which occurrence it is, from 0 */
    for (long back = 0; back <= span && wday - back >= sday; back++) {
        index = occurrence_index(e, wday - back, sday, iv);
        if (index >= 0) {
            first = wday - back;
            break;
        }
    }
    if (first < 0 || (e->rrule.count && index >= e->rrule.count) || excluded(e, first)) {
        return false;
    }

    if (occurrence) {
        ical_dt_t o;
        from_day_number(first, &o);
        o.hour = e->start.hour;
        o.minute = e->start.minute;
        *occurrence = o;
    }
    return true;
}

long ical_last_day(const ical_event_t *e)
{
    if (!e) {
        return 0;
    }
    long sday = ical_day_number(&e->start);
    long eday = e->end.year ? ical_day_number(&e->end) : sday;
    if (eday < sday) {
        eday = sday;
    }

    if (e->rrule.freq == ICAL_FREQ_NONE || e->rrule.opaque) {
        return eday;
    }
    if (e->rrule.until.year) {
        return ical_day_number(&e->rrule.until);
    }
    if (e->rrule.count) {
        /* Walk it. A bounded count is small by definition, and getting the
         * last day right is what keeps a prune from deleting a series that is
         * still running. */
        long d = sday;
        int seen = 0;
        for (long probe = sday; probe < sday + 366L * 100 && seen < e->rrule.count; probe++) {
            ical_dt_t c;
            from_day_number(probe, &c);
            if (ical_occurs_on(e, c.year, c.month, c.day, NULL)) {
                seen++;
                d = probe;
            }
        }
        return d + (eday - sday);
    }
    return 0;                    /* forever */
}

/* --- parsing -------------------------------------------------------------- */

static void copy_into(char *dst, size_t cap, const char *src, bool *trunc)
{
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1;
        if (trunc) {
            *trunc = true;
        }
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static void keep_extra(ical_event_t *e, const char *line)
{
    size_t n = strlen(line);
    if (e->extra_len + n + 1 > ICAL_EXTRA_MAX) {
        e->truncated = true;
        return;
    }
    memcpy(e->extra + e->extra_len, line, n + 1);
    e->extra_len += n + 1;
}

void ical_make_uid(ical_event_t *e, unsigned seq)
{
    if (!e || e->uid[0]) {
        return;
    }
    unsigned h = 2166136261u;
    const char *parts[3] = {e->summary, e->location, e->description};
    for (int i = 0; i < 3; i++) {
        for (const unsigned char *p = (const unsigned char *)parts[i]; *p; p++) {
            h ^= *p;
            h *= 16777619u;
        }
    }
    h ^= (unsigned)ical_day_number(&e->start);
    h *= 16777619u;
    snprintf(e->uid, sizeof e->uid, "%08x-%u@aether", h, seq);
}

static void dt_property(
    ical_event_t *e, const char *line, const char *name, const char *params, const char *value)
{
    bool is_start = dirfmt_ieq(name, "DTSTART");
    bool dateonly = false;
    ical_dt_t dt;
    if (!parse_dt(value, &dt, &dateonly)) {
        keep_extra(e, line);
        return;
    }
    if (dirfmt_ihas(params, "VALUE=DATE")) {
        dateonly = true;
    }
    if (dirfmt_ihas(params, "TZID")) {
        e->foreign_tz = true;
    }
    if (is_start) {
        e->start = dt;
        e->all_day = dateonly;
        return;
    }
    /* An all-day DTEND is EXCLUSIVE: a single day on the 5th is written
     * 0805/0806. Stored inclusive, or every one-day event covers two squares. */
    if (dateonly) {
        long d = ical_day_number(&dt) - 1;
        ical_dt_t inc;
        from_day_number(d, &inc);
        inc.hour = inc.minute = 0;
        dt = inc;
    }
    e->end = dt;
}
static void exdate_property(ical_event_t *e, char *value)
{
    for (char *tok = strtok(value, ","); tok; tok = strtok(NULL, ",")) {
        if (e->nexdate >= ICAL_EXDATE_MAX) {
            e->truncated = true;
            return;
        }
        ical_dt_t d;
        if (parse_dt(tok, &d, NULL)) {
            e->exdate[e->nexdate++] = d;
        }
    }
}
/* A text property kept in the event: the field it lands in, or NULL. */
static char *text_field(ical_event_t *e, const char *name, size_t *size)
{
    if (dirfmt_ieq(name, "SUMMARY")) {
        *size = sizeof e->summary;
        return e->summary;
    }
    if (dirfmt_ieq(name, "LOCATION")) {
        *size = sizeof e->location;
        return e->location;
    }
    if (dirfmt_ieq(name, "DESCRIPTION")) {
        *size = sizeof e->description;
        return e->description;
    }
    return NULL;
}
static void event_property(
    ical_event_t *e, const char *line, const char *name, const char *params, char *value)
{
    size_t size;
    char *field = text_field(e, name, &size);
    if (field) {
        dirfmt_unescape(value);
        copy_into(field, size, value, &e->truncated);
    } else if (dirfmt_ieq(name, "DTSTART") || dirfmt_ieq(name, "DTEND")) {
        dt_property(e, line, name, params, value);
    } else if (dirfmt_ieq(name, "UID")) {
        copy_into(e->uid, sizeof e->uid, value, NULL);
    } else if (dirfmt_ieq(name, "RRULE")) {
        parse_rrule(value, &e->rrule);
        if (e->rrule.opaque) {
            keep_extra(e, line); /* re-emitted intact */
        }
    } else if (dirfmt_ieq(name, "EXDATE")) {
        exdate_property(e, value);
    } else if (!dirfmt_ieq(name, "DTSTAMP") && !dirfmt_ieq(name, "CREATED") &&
               !dirfmt_ieq(name, "LAST-MODIFIED") && !dirfmt_ieq(name, "SEQUENCE")) {
        /* Those four are bookkeeping, rewritten on export. */
        keep_extra(e, line);
    }
}
/* One line inside a VEVENT, whose BEGIN/END are already handled. */
static void event_line(ical_event_t *e, const char *line, char *work, bool *in_alarm)
{
    /* A VALARM is a block inside the event. Only its TRIGGER is kept; the
     * ACTION and DESCRIPTION inside it describe a thing this device does
     * not do (send mail, run a program), so they are not carried into
     * `extra` where they would be re-emitted as a promise. */
    if (dirfmt_ieq(line, "BEGIN:VALARM") || dirfmt_ieq(line, "END:VALARM")) {
        *in_alarm = dirfmt_ieq(line, "BEGIN:VALARM");
        return;
    }
    memcpy(work, line, strlen(line) + 1);
    char *name;
    char *params;
    char *value;
    if (!dirfmt_split(work, &name, &params, &value)) {
        return;
    }
    if (!*in_alarm) {
        event_property(e, line, name, params, value);
    } else if (dirfmt_ieq(name, "TRIGGER")) {
        int m = parse_trigger(value);
        if (m >= 0) {
            e->alarm_min = m;
        }
    }
}
int ical_parse(const char *text, size_t len, ical_event_t *out, int max)
{
    if (!text || !out || max <= 0) {
        return 0;
    }

    dirfmt_reader_t r;
    dirfmt_reader_init(&r, text, len);
    static char line[2048];
    char work[2048];

    int n = 0;
    bool in_event = false;
    bool in_alarm = false;

    while (dirfmt_line(&r, line, sizeof line, NULL)) {
        if (dirfmt_ieq(line, "BEGIN:VEVENT")) {
            if (n >= max) {
                break;
            }
            memset(&out[n], 0, sizeof(out[n]));
            out[n].alarm_min = -1;
            out[n].rrule.interval = 1;
            in_event = true;
        } else if (in_event && dirfmt_ieq(line, "END:VEVENT")) {
            ical_event_t *e = &out[n];
            if (!e->end.year) {
                e->end = e->start;
            }
            if (e->start.year) {
                ical_make_uid(e, (unsigned)n);
                n++;
            }
            in_event = in_alarm = false;
        } else if (in_event) {
            event_line(&out[n], line, work, &in_alarm);
        }
    }
    return n;
}

/* --- emitting ------------------------------------------------------------- */

typedef struct {
    char *p;
    size_t left;
    bool ok;
} out_t;

static void put(out_t *o, const char *s)
{
    size_t n = strlen(s);
    if (n >= o->left) {
        o->ok = false;
        return;
    }
    memcpy(o->p, s, n);
    o->p += n;
    o->left -= n;
    *o->p = '\0';
}

static void put_esc(out_t *o, const char *s)
{
    char buf[ICAL_DESC_MAX * 2 + 4];
    if (!dirfmt_escape(s, buf, sizeof buf)) {
        o->ok = false;
    }
    put(o, buf);
}

static void put_dt(out_t *o, const ical_dt_t *d, bool all_day)
{
    char buf[32];
    if (all_day) {
        snprintf(buf, sizeof buf, "%04d%02d%02d", d->year, d->month, d->day);
    } else {
        snprintf(buf, sizeof buf, "%04d%02d%02dT%02d%02d00", d->year, d->month, d->day, d->hour, d->minute);
    }
    put(o, buf);
}

static void emit_dates(out_t *o, const ical_event_t *e)
{
    const char *date = e->all_day ? ";VALUE=DATE:" : ":";
    put(o, "DTSTART");
    put(o, date);
    put_dt(o, &e->start, e->all_day);
    put(o, "\r\nDTEND");
    put(o, date);
    if (e->all_day) {
        /* Back to exclusive on the way out, which is what the format says and
         * what every other reader expects. */
        ical_dt_t x;
        from_day_number(ical_day_number(e->end.year ? &e->end : &e->start) + 1, &x);
        x.hour = x.minute = 0;
        put_dt(o, &x, true);
    } else {
        put_dt(o, e->end.year ? &e->end : &e->start, false);
    }
    put(o, "\r\n");
}
static void emit_text(out_t *o, const char *name, const char *text)
{
    if (text[0]) {
        put(o, name);
        put_esc(o, text);
        put(o, "\r\n");
    }
}
/* An opaque rule was kept in `extra` and is re-emitted from there, so only
 * a rule we understand is written back out from the struct. */
static void emit_rrule(out_t *o, const ical_event_t *e)
{
    if (e->rrule.freq == ICAL_FREQ_NONE || e->rrule.opaque) {
        return;
    }
    static const char *F[] = {"", "DAILY", "WEEKLY", "MONTHLY", "YEARLY"};
    char buf[128];
    snprintf(buf, sizeof buf, "RRULE:FREQ=%s", F[e->rrule.freq]);
    put(o, buf);
    if (e->rrule.interval > 1) {
        snprintf(buf, sizeof buf, ";INTERVAL=%d", e->rrule.interval);
        put(o, buf);
    }
    const char *sep = ";BYDAY=";
    for (int i = 0; i < 7; i++) {
        if (e->rrule.byday & (1u << i)) {
            put(o, sep);
            put(o, DAYS[i]);
            sep = ",";
        }
    }
    if (e->rrule.count) {
        snprintf(buf, sizeof buf, ";COUNT=%d", e->rrule.count);
        put(o, buf);
    }
    if (e->rrule.until.year) {
        put(o, ";UNTIL=");
        put_dt(o, &e->rrule.until, e->all_day);
    }
    put(o, "\r\n");
}
size_t ical_emit(const ical_event_t *e, char *out, size_t max)
{
    if (!e || !out || max < 64) {
        return 0;
    }
    out_t o = {out, max - 1, true};
    out[0] = '\0';

    put(&o, "BEGIN:VEVENT\r\nUID:");
    put(&o, e->uid[0] ? e->uid : "aether");
    put(&o, "\r\n");
    emit_dates(&o, e);
    emit_text(&o, "SUMMARY:", e->summary);
    emit_text(&o, "LOCATION:", e->location);
    emit_text(&o, "DESCRIPTION:", e->description);
    emit_rrule(&o, e);

    for (int i = 0; i < e->nexdate; i++) {
        put(&o, i ? "," : "EXDATE:");
        put_dt(&o, &e->exdate[i], e->all_day);
    }
    if (e->nexdate) {
        put(&o, "\r\n");
    }

    if (e->alarm_min >= 0) {
        char buf[ICAL_SUMMARY_MAX + 128];
        snprintf(buf, sizeof buf,
            "BEGIN:VALARM\r\nACTION:DISPLAY\r\nTRIGGER:-PT%" PRId32 "M\r\n"
            "DESCRIPTION:%s\r\nEND:VALARM\r\n",
            e->alarm_min, e->summary[0] ? e->summary : "Event");
        put(&o, buf);
    }

    for (size_t i = 0; i < e->extra_len;) {
        const char *line = e->extra + i;
        put(&o, line);
        put(&o, "\r\n");
        i += strlen(line) + 1;
    }

    put(&o, "END:VEVENT\r\n");
    return o.ok ? (size_t)(o.p - out) : 0;
}

size_t ical_emit_all(const ical_event_t *v, int n, char *out, size_t max)
{
    if (!out || !max) {
        return 0;
    }
    out_t o = {out, max - 1, true};
    out[0] = '\0';
    put(&o, "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//Aether//Calendar//EN\r\n");
    if (!o.ok) {
        return 0;
    }

    size_t used = (size_t)(o.p - out);
    for (int i = 0; i < n; i++) {
        size_t got = ical_emit(&v[i], out + used, max - used);
        if (!got) {
            return 0;
        }
        used += got;
    }
    o.p = out + used;
    o.left = max - 1 - used;
    put(&o, "END:VCALENDAR\r\n");
    return o.ok ? (size_t)(o.p - out) : 0;
}
