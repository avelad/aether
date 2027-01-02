#include "cal_remind.h"

#include <stddef.h>

#define DAY_MIN 1440L

static uint32_t hash(const char *text)
{
    uint32_t h = 2166136261u; /* FNV-1a */
    for (; *text; text++) {
        h = (h ^ (uint8_t)*text) * 16777619u;
    }
    return h;
}

static long floor_day(long minutes)
{
    return minutes >= 0 ? minutes / DAY_MIN : -((-minutes + DAY_MIN - 1) / DAY_MIN);
}

/* The date of a day number: the inverse of ical_day_number(), by Howard
 * Hinnant's civil_from_days. */
static ical_dt_t date_of(long day)
{
    const long z = day + 719468;
    const long era = (z >= 0 ? z : z - 146096) / 146097;
    const long doe = z - era * 146097;
    const long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const long mp = (5 * doy + 2) / 153;
    const long month = mp < 10 ? mp + 3 : mp - 9;
    ical_dt_t d = {0};
    d.year = (int16_t)(yoe + era * 400 + (month <= 2));
    d.month = (int8_t)month;
    d.day = (int8_t)(doy - (153 * mp + 2) / 5 + 1);
    return d;
}

static bool occurs(const ical_event_t *e, long day, ical_dt_t *start)
{
    const ical_dt_t d = date_of(day);
    return ical_occurs_on(e, d.year, d.month, d.day, start);
}

/* The words change only at these points, so a body is rewritten a few times
 * over a reminder's life and not once a minute. */
static int phrase_of(int minutes, int days)
{
    if (minutes > 60) {
        return 6 + days;
    }
    if (minutes > 30) {
        return 5;
    }
    if (minutes > 10) {
        return 4;
    }
    if (minutes > 1) {
        return 3;
    }
    return minutes >= 0 ? 2 : 1;
}

static cal_remind_live_t *find(cal_remind_t *s, uint32_t event, long start)
{
    for (int i = 0; i < CAL_REMIND_MAX; i++) {
        if (s->live[i].used && s->live[i].event == event && s->live[i].start == start) {
            return &s->live[i];
        }
    }
    return NULL;
}

static cal_remind_live_t *vacant(cal_remind_t *s)
{
    for (int i = 0; i < CAL_REMIND_MAX; i++) {
        if (!s->live[i].used) {
            return &s->live[i];
        }
    }
    return NULL;
}

/* The occurrence of `e` on `day`, when there is something to say about it. */
static bool consider(cal_remind_t *s, const ical_event_t *e, long day, long now, cal_reminder_t *out)
{
    ical_dt_t at;
    if (!occurs(e, day, &at)) {
        return false;
    }
    const long start = day * DAY_MIN + ical_minute_of_day(&at);
    const uint32_t event = hash(e->uid);
    cal_remind_live_t *l = find(s, event, start);
    const bool fresh = !l;
    if (fresh) {
        const long due = start - e->alarm_min;
        if (now < due || now > due + CAL_REMIND_GRACE_MIN) {
            return false;
        }
        l = vacant(s);
        if (!l) {
            return false; /* said when one of the others is over, if still in time */
        }
        *l = (cal_remind_live_t){.event = event, .start = start, .used = true};
    }
    const int minutes = (int)(start - now);
    const int days = (int)(day - floor_day(now));
    const int phrase = phrase_of(minutes, days);
    if (!fresh && phrase == l->phrase) {
        return false;
    }
    l->phrase = phrase;
    *out = (cal_reminder_t){.event = e,
        .start = at,
        .minutes = minutes,
        .days = days,
        .id = event ^ (uint32_t)start * 2654435761u,
        .fresh = fresh};
    return true;
}

int cal_remind_step(cal_remind_t *s, const ical_event_t *events, int count, long now_min,
    void (*say)(const cal_reminder_t *r))
{
    for (int i = 0; i < CAL_REMIND_MAX; i++) {
        if (s->live[i].used && now_min > s->live[i].start + CAL_REMIND_GRACE_MIN) {
            s->live[i].used = false;
        }
    }
    int said = 0;
    for (int i = 0; i < count; i++) {
        const ical_event_t *e = &events[i];
        if (e->alarm_min < 0 || e->all_day) {
            continue;
        }
        /* What is due or showing starts between an hour ago and the reminder's
         * lead from now: no other day can hold it. */
        const long last = floor_day(now_min + e->alarm_min);
        for (long day = floor_day(now_min - CAL_REMIND_GRACE_MIN); day <= last; day++) {
            cal_reminder_t r;
            if (consider(s, e, day, now_min, &r)) {
                say(&r);
                said++;
            }
        }
    }
    return said;
}
