/*
 * ical — VEVENT, ours rather than vendored.
 *
 * The stored file IS an .ics, for the same reason the address book is a .vcf:
 * import appends, export copies, and the properties this build does not model
 * survive a round trip because they are never discarded.
 *
 * The line format is dirfmt's — vCard and iCalendar are the same RFC 2425
 * content-line format underneath, and sharing it means a folding bug is fixed
 * once. Only the property names differ, and those are here.
 *
 * WHAT IS DELIBERATELY NOT HERE: VTODO, VJOURNAL, VFREEBUSY, attendees,
 * attachments, and VTIMEZONE. This device has one time zone and no way to send
 * an invitation, so modelling any of that would be modelling a promise it
 * cannot keep.
 */
#ifndef ICAL_H
#define ICAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ICAL_SUMMARY_MAX  64
#define ICAL_LOCATION_MAX 64
#define ICAL_DESC_MAX     192
#define ICAL_UID_MAX      64
#define ICAL_EXTRA_MAX    384
#define ICAL_EXDATE_MAX   8

/* A wall-clock date and time, in the device's own zone. There is no offset
 * field on purpose: this device has one zone, so an event is at the time it
 * says. A UTC (`Z`) time in an imported file is converted on the way in; a
 * TZID we do not know is read as local and the event is flagged. */
typedef struct {
    int16_t year;
    int8_t  month, day;      /* 1-12, 1-31 */
    int8_t  hour, minute;    /* 0 when the event is all-day */
} ical_dt_t;

typedef enum {
    ICAL_FREQ_NONE = 0,
    ICAL_FREQ_DAILY,
    ICAL_FREQ_WEEKLY,
    ICAL_FREQ_MONTHLY,
    ICAL_FREQ_YEARLY,
} ical_freq_t;

/* The RRULE subset this build expands. Anything outside it -- BYSETPOS,
 * BYMONTHDAY lists, BYWEEKNO, an ordinal BYDAY like 3MO -- is NOT expanded;
 * the rule is kept verbatim, `opaque` is set, and the event shows on its start
 * date alone. Guessing at a rule we do not implement would put appointments on
 * days they are not on, which is worse than showing one. */
typedef struct {
    ical_freq_t freq;
    int         interval;        /* 1 when unstated */
    uint8_t     byday;           /* bit 0 = Monday … bit 6 = Sunday; 0 = unset */
    int         count;           /* 0 = unbounded */
    ical_dt_t   until;           /* year 0 = unset */
    bool        opaque;          /* carried, not understood, not expanded */
} ical_rrule_t;

typedef struct {
    char      uid[ICAL_UID_MAX];
    char      summary[ICAL_SUMMARY_MAX];
    char      location[ICAL_LOCATION_MAX];
    char      description[ICAL_DESC_MAX];

    ical_dt_t start;
    ical_dt_t end;
    bool      all_day;

    ical_rrule_t rrule;
    ical_dt_t    exdate[ICAL_EXDATE_MAX];   /* occurrences deleted one by one */
    int          nexdate;

    /* Minutes before the start, or -1 for no reminder. One per event: two
     * would double the scheduling machinery for something nobody sets. */
    int16_t alarm_min;

    bool foreign_tz;   /* a TZID we do not know; read as local time */

    char   extra[ICAL_EXTRA_MAX];
    size_t extra_len;
    bool   truncated;
} ical_event_t;

/* Parse every VEVENT in `text`. Returns how many were filled in, up to `max`. */
int ical_parse(const char *text, size_t len, ical_event_t *out, int max);

/* One event, and a whole calendar file. Both NUL-terminate; 0 means it did not
 * fit. `ical_emit_all` writes the VCALENDAR wrapper. */
size_t ical_emit(const ical_event_t *e, char *out, size_t max);
size_t ical_emit_all(const ical_event_t *v, int n, char *out, size_t max);

/* --- dates ---------------------------------------------------------------- */

/* Days since 1970-01-01. The single comparable number the app sorts and
 * compares by; matches cal_days_from_civil so the two agree. */
long ical_day_number(const ical_dt_t *d);

/* Minutes since midnight. 0 for an all-day event. */
int ical_minute_of_day(const ical_dt_t *d);

/* Does this event fall on the given day, recurrence and exceptions included?
 * `occurrence`, when given, receives the start on that day. */
bool ical_occurs_on(const ical_event_t *e, int year, int month, int day,
                    ical_dt_t *occurrence);

/* The event's last day, or 0 if it recurs forever. Used to decide what a prune
 * may delete: an event that still has occurrences ahead of it is not past,
 * whenever it started. */
long ical_last_day(const ical_event_t *e);

/* A stable id for an event that has none, derived from its contents so the
 * same event imported twice does not become two. */
void ical_make_uid(ical_event_t *e, unsigned seq);

#ifdef __cplusplus
}
#endif

#endif
