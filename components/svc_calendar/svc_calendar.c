/*
 * The calendar's schedule, store and birthdays.
 *
 * Three timing rules are worth reading before changing anything here.
 *
 * A reminder that is late does not fire. Turn the device on after a week away
 * and yesterday's nine o'clock meeting must not slide a banner in — the moment
 * has passed and a notification about it is noise. One hour of grace, and
 * anything older is marked delivered in silence.
 *
 * A reminder that is showing gets UPDATED, not re-posted. "in 15 minutes" is
 * wrong five minutes later, but posting again would stack a copy and re-show
 * the banner, so the body is rewritten in place — and only when the phrase
 * actually changes, which is three or four times, not sixty.
 *
 * Birthdays are not scheduled at all. They are a question about the address
 * book with a yes/no answer, asked when the device is picked up: at boot, and
 * on unlock. Firing them at midnight would put them in a shade nobody is
 * looking at. The last day they were shown lives in NVS so they are shown once.
 */
#include "svc_calendar.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "esp_heap_caps.h"
#include "nvs.h"
#include "os_core.h"
#include "os_lock.h"
#include "os_storage.h"
#include "os_notify.h"
#include "os_store.h"
#include "vcard.h"

#define APP_ID    "calendar"
#define ICS_PATH  OS_STORE_ROOT "/calendar.ics"
#define VCF_PATH  OS_STORE_ROOT "/contacts.vcf"
#define FILE_MAX  (320u * 1024u)
#define MAX_BDAY  512
#define GRACE_MIN 60      /* how late a reminder may be and still fire */

typedef struct {
    int8_t month, day;
    char name[64];
} bday_t;

static ical_event_t *s_ev;
static int s_count;
static bool s_unreadable;

static bday_t *s_bday;
static int s_nbday;

static const svc_calendar_words_t *s_words;

static int s_focus_y, s_focus_m, s_focus_d;
static bool s_have_focus;

/* Which event has a live reminder, and the phrase it is currently showing, so
 * the body is only rewritten when it would actually read differently. */
static char s_live_uid[ICAL_UID_MAX];
static char s_live_title[ICAL_SUMMARY_MAX];
static int s_live_phrase = -9999;

static void *big_alloc(size_t n)
{
    void *p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
    return p ? p : heap_caps_malloc(n, MALLOC_CAP_DEFAULT);
}

void svc_calendar_set_words(const svc_calendar_words_t *w)
{
    s_words = w;
}

/* --- today ---------------------------------------------------------------- */

static void now_parts(int *y, int *m, int *d, int *min_of_day)
{
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    if (y) {
        *y = tm.tm_year + 1900;
    }
    if (m) {
        *m = tm.tm_mon + 1;
    }
    if (d) {
        *d = tm.tm_mday;
    }
    if (min_of_day) {
        *min_of_day = tm.tm_hour * 60 + tm.tm_min;
    }
}

static long today_number(void)
{
    int y;
    int m;
    int d;
    now_parts(&y, &m, &d, NULL);
    ical_dt_t t = {(int16_t)y, (int8_t)m, (int8_t)d, 0, 0};
    return ical_day_number(&t);
}

/* --- the store ------------------------------------------------------------ */

/* Bumped wherever the events change. Every mutation goes through save(), and
 * every wholesale replacement through load() or the birthday rebuild, so those
 * three are the whole of it -- there is no path that edits an event and does
 * not end in one of them. See svc_calendar_revision(). */
static uint32_t s_revision;

uint32_t svc_calendar_revision(void)
{
    return s_revision;
}

static void load(void)
{
    s_revision++;
    s_count = 0;
    s_unreadable = false;
    if (!s_ev || !os_store_ready()) {
        return;
    }

    char *buf = big_alloc(FILE_MAX);
    if (!buf) {
        return;
    }
    int n = os_store_read(ICS_PATH, buf, FILE_MAX);
    if (n > 0) {
        s_count = ical_parse(buf, (size_t)n, s_ev, SVC_CAL_MAX_EVENTS);
    } else if (n < 0) {
        /* -1 is "missing" AND "too big to read", and those call for opposite
         * behaviour: one is an empty calendar, the other is a calendar that
         * must not be written over. The file either opens or it does not. */
        FILE *f = fopen(ICS_PATH, "rb");
        if (f) {
            s_unreadable = true;
            fclose(f);
        }
    }
    free(buf);
}

bool svc_calendar_unreadable(void)
{
    return s_unreadable;
}

static svc_cal_err_t save(void)
{
    /* Before the early returns: the events in memory have already changed by
     * the time anything asks to write them, and a screen showing them is stale
     * whether or not the write succeeds. */
    s_revision++;
    if (!os_store_ready()) {
        return SVC_CAL_FAILED;
    }
    /* Never over a file we could not read. Overwriting what we failed to
     * understand is exactly how a calendar disappears without anybody
     * touching it. */
    if (s_unreadable) {
        return SVC_CAL_UNREADABLE;
    }
    if (s_count == 0) {
        return os_store_remove(ICS_PATH) ? SVC_CAL_OK : SVC_CAL_FAILED;
    }

    char *buf = big_alloc(FILE_MAX);
    if (!buf) {
        return SVC_CAL_FAILED;
    }
    size_t n = ical_emit_all(s_ev, s_count, buf, FILE_MAX);
    bool ok = n && os_store_write(ICS_PATH, buf, n);
    free(buf);
    if (ok) {
        return SVC_CAL_OK;
    }
    return os_store_low() ? SVC_CAL_NO_SPACE : SVC_CAL_FAILED;
}

int svc_calendar_count(void)
{
    return s_count;
}

static int find_uid(const char *uid)
{
    if (!uid || !uid[0]) {
        return -1;
    }
    for (int i = 0; i < s_count; i++) {
        if (strcmp(s_ev[i].uid, uid) == 0) {
            return i;
        }
    }
    return -1;
}

svc_cal_err_t svc_calendar_put(const ical_event_t *e)
{
    if (!e || !s_ev) {
        return SVC_CAL_FAILED;
    }
    int i = find_uid(e->uid);
    if (i >= 0) {
        s_ev[i] = *e;
    } else {
        if (s_count >= SVC_CAL_MAX_EVENTS) {
            return SVC_CAL_FULL;
        }
        s_ev[s_count] = *e;
        ical_make_uid(&s_ev[s_count], (unsigned)s_count);
        s_count++;
    }
    return save();
}

svc_cal_err_t svc_calendar_remove(const char *uid)
{
    int i = find_uid(uid);
    if (i < 0) {
        return SVC_CAL_OK;
    }
    memmove(&s_ev[i], &s_ev[i + 1], sizeof(ical_event_t) * (size_t)(s_count - i - 1));
    s_count--;
    return save();
}

/* --- what is on a day ----------------------------------------------------- */

static int cmp_when(const void *a, const void *b)
{
    const ical_event_t *x = a;
    const ical_event_t *y = b;
    if (x->all_day != y->all_day) {
        return x->all_day ? -1 : 1;
    }
    int mx = ical_minute_of_day(&x->start);
    int my = ical_minute_of_day(&y->start);
    if (mx != my) {
        return mx - my;
    }
    return strcmp(x->summary, y->summary);
}

int svc_calendar_on_day(int year, int month, int day, ical_event_t *out, int max)
{
    if (!out || max <= 0 || !s_ev) {
        return 0;
    }
    int n = 0;
    for (int i = 0; i < s_count && n < max; i++) {
        ical_dt_t occ;
        if (!ical_occurs_on(&s_ev[i], year, month, day, &occ)) {
            continue;
        }
        out[n] = s_ev[i];
        /* The occurrence's own date, so a repeat shows the day it lands on
         * rather than the day the series began. */
        out[n].start = occ;
        n++;
    }
    if (n > 1) {
        qsort(out, (size_t)n, sizeof(ical_event_t), cmp_when);
    }
    return n;
}

bool svc_calendar_any_on(int year, int month, int day)
{
    for (int i = 0; i < s_count; i++) {
        if (ical_occurs_on(&s_ev[i], year, month, day, NULL)) {
            return true;
        }
    }
    return false;
}

/* --- birthdays ------------------------------------------------------------ */

void svc_calendar_refresh_birthdays(void)
{
    s_revision++;
    s_nbday = 0;
    if (!s_bday || !os_store_ready()) {
        return;
    }

    char *buf = big_alloc(FILE_MAX);
    if (!buf) {
        return;
    }
    int n = os_store_read(VCF_PATH, buf, FILE_MAX);
    if (n > 0) {
        /* The whole book in one pass. vcard_parse stops at `max` and does not
         * report where it stopped, so parsing in batches would silently read
         * only the first batch -- which would have meant birthdays quietly
         * missing for everyone past the 64th contact. Transient: the vcards go
         * back immediately and only a month, a day and a name are kept. */
        vcard_t *v = big_alloc(sizeof(vcard_t) * MAX_BDAY);
        if (v) {
            int got = vcard_parse(buf, (size_t)n, v, MAX_BDAY, NULL);
            for (int i = 0; i < got && s_nbday < MAX_BDAY; i++) {
                int y;
                int m;
                int d;
                if (!vcard_bday_get(&v[i], &y, &m, &d)) {
                    continue;
                }
                s_bday[s_nbday].month = (int8_t)m;
                s_bday[s_nbday].day = (int8_t)d;
                vcard_display_name(&v[i], s_bday[s_nbday].name, sizeof s_bday[0].name);
                s_nbday++;
            }
            free(v);
        }
    }
    free(buf);
}

int svc_calendar_birthdays_on(int year, int month, int day, char names[][64], int max)
{
    (void)year;                       /* a birthday is a month and a day */
    int n = 0;
    for (int i = 0; i < s_nbday && n < max; i++) {
        if (s_bday[i].month == month && s_bday[i].day == day) {
            snprintf(names[n++], 64, "%s", s_bday[i].name);
        }
    }
    return n;
}

/* --- the reminder --------------------------------------------------------- */

/* The phrase only changes at these thresholds, so the body is rewritten three
 * or four times over a reminder's life and not once a minute. */
static int phrase_bucket(int minutes)
{
    if (minutes > 30) {
        return 4;
    }
    if (minutes > 10) {
        return 3;
    }
    if (minutes > 1) {
        return 2;
    }
    if (minutes >= 0) {
        return 1;
    }
    return 0;                          /* already started */
}

static void reminder_tick(void)
{
    if (!s_words || !s_words->reminder) {
        return;
    }

    int y;
    int m;
    int d;
    int nowmin;
    now_parts(&y, &m, &d, &nowmin);

    /* Only today's and tomorrow's occurrences can have a live reminder, and a
     * reminder never leads by more than four weeks.
     *
     * NOT ON THE STACK. sizeof(ical_event_t) is 880 bytes, so thirty-two of
     * them is 27.5 KB -- and this runs on the LVGL task, whose stack is 16 KB.
     * It crashed the board with a stack-protection fault the first time a
     * microSD card was in the slot, and only then: with no card the calendar
     * has no events, svc_calendar_on_day() returns without writing a byte into
     * the array, and nothing ever touches the overflowed part of the frame. A
     * 27.5 KB frame that only faults once there is data in it is exactly the
     * kind of bug no host test finds.
     *
     * Static is safe here: os_core drives every registered tick from the one
     * LVGL task, so there is no second caller. */
    static ical_event_t day[32];
    int n = svc_calendar_on_day(y, m, d, day, (int)(sizeof day / sizeof day[0]));

    for (int i = 0; i < n; i++) {
        const ical_event_t *e = &day[i];
        if (e->alarm_min < 0 || e->all_day) {
            continue;
        }

        int start = ical_minute_of_day(&e->start);
        int fire = start - e->alarm_min;
        int until = start - nowmin;

        if (nowmin < fire) {
            continue;                 /* not yet */
        }
        if (nowmin > fire + GRACE_MIN) {
            continue;     /* too late to be useful */
        }

        char body[128];
        s_words->reminder(e, until, body, sizeof body);

        if (strcmp(s_live_uid, e->uid) != 0) {
            os_notify_post(APP_ID, OS_NOTE_INFO, e->summary, body);
            snprintf(s_live_uid, sizeof s_live_uid, "%s", e->uid);
            snprintf(s_live_title, sizeof s_live_title, "%s", e->summary);
            s_live_phrase = phrase_bucket(until);
            /* Where tapping it should land. */
            s_focus_y = y;
            s_focus_m = m;
            s_focus_d = d;
            s_have_focus = true;
        } else if (phrase_bucket(until) != s_live_phrase) {
            os_notify_update(APP_ID, s_live_title, body);
            s_live_phrase = phrase_bucket(until);
        }
        return;                       /* one live reminder at a time */
    }
    s_live_uid[0] = '\0';
    s_live_phrase = -9999;
}

bool svc_calendar_take_focus_day(int *year, int *month, int *day)
{
    if (!s_have_focus) {
        return false;
    }
    if (year) {
        *year = s_focus_y;
    }
    if (month) {
        *month = s_focus_m;
    }
    if (day) {
        *day = s_focus_d;
    }
    s_have_focus = false;
    return true;
}

/* --- birthdays, once a day, when the device is picked up ------------------ */

static long stored_bday_day(void)
{
    nvs_handle_t h;
    int32_t v = 0;
    if (nvs_open("calendar", NVS_READONLY, &h) != ESP_OK) {
        return 0;
    }
    if (nvs_get_i32(h, "bdayday", &v) != ESP_OK) {
        v = 0;
    }
    nvs_close(h);
    return (long)v;
}

static void store_bday_day(long d)
{
    nvs_handle_t h;
    if (nvs_open("calendar", NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    nvs_set_i32(h, "bdayday", (int32_t)d);
    nvs_commit(h);
    nvs_close(h);
}

static void birthday_check(void)
{
    if (!s_words || !s_words->birthday) {
        return;
    }
    long today = today_number();
    if (today == stored_bday_day()) {
        return;
    }

    int y;
    int m;
    int d;
    now_parts(&y, &m, &d, NULL);
    static char names[8][64];
    int n = svc_calendar_birthdays_on(y, m, d, names, 8);
    /* The day is recorded whether or not there were any: "already asked today"
     * is the thing being remembered, not "already announced". */
    store_bday_day(today);
    if (n <= 0) {
        return;
    }

    char title[64];
    char body[160];
    s_words->birthday((const char (*)[64])names, n, title, sizeof title, body, sizeof body);
    os_notify_post(APP_ID, OS_NOTE_INFO, title, body);
    s_focus_y = y;
    s_focus_m = m;
    s_focus_d = d;
    s_have_focus = true;
}

static void on_unlock(void)
{
    birthday_check();
}

static void tick(void)
{
    static long last_day = -1;
    long today = today_number();
    if (today != last_day) {
        last_day = today;
        svc_calendar_refresh_birthdays();
        /* No second way in is needed: the lock screen is always there, so an
         * unlock always happens before anybody looks at the screen. */
    }
    reminder_tick();
}

/* --- import and prune ----------------------------------------------------- */

static int read_file(const char *path, char *buf, size_t max)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return -1;
    }
    size_t n = fread(buf, 1, max, f);
    fclose(f);
    return (int)n;
}

static bool same_event(const ical_event_t *a, const ical_event_t *b)
{
    if (a->uid[0] && b->uid[0] && strcmp(a->uid, b->uid) == 0) {
        return true;
    }
    return ical_day_number(&a->start) == ical_day_number(&b->start) &&
           ical_minute_of_day(&a->start) == ical_minute_of_day(&b->start) &&
           strcmp(a->summary, b->summary) == 0;
}

svc_cal_match_t svc_calendar_match(const ical_event_t *e)
{
    if (!e || !s_ev) {
        return SVC_CAL_MATCH_NONE;
    }
    if (find_uid(e->uid) >= 0) {
        return SVC_CAL_MATCH_UID;
    }
    for (int k = 0; k < s_count; k++) {
        if (same_event(&s_ev[k], e)) {
            return SVC_CAL_MATCH_TIME;
        }
    }
    return SVC_CAL_MATCH_NONE;
}

static ical_event_t *s_incoming;
static int s_nincoming;

/* Parses the file into s_incoming. `vevents` is how many the file claimed to
 * hold, so the summary can say how many did not survive the parse -- the
 * difference between "12 of 13" and quietly importing 12. */
static int scan(const char *path, int *vevents)
{
    *vevents = 0;
    char *buf = big_alloc(FILE_MAX);
    if (!buf) {
        return 0;
    }
    int n = read_file(path, buf, FILE_MAX);
    if (!s_incoming) {
        s_incoming = big_alloc(sizeof(ical_event_t) * SVC_CAL_MAX_EVENTS);
    }
    s_nincoming = 0;
    if (s_incoming && n > 0) {
        s_nincoming = ical_parse(buf, (size_t)n, s_incoming, SVC_CAL_MAX_EVENTS);
    }
    for (int k = 0; n > 0 && k + 12 <= n; k++) {
        if (strncasecmp(buf + k, "BEGIN:VEVENT", 12) == 0) {
            (*vevents)++;
        }
    }
    free(buf);
    return s_nincoming;
}

int svc_calendar_scan_file(const char *path, svc_cal_scan_t *out)
{
    svc_cal_scan_t r;
    memset(&r, 0, sizeof r);
    int claimed = 0;
    int total = scan(path, &claimed);
    long today = today_number();
    long best = 0;
    long earliest = 0;
    for (int i = 0; i < total; i++) {
        bool d = false;
        for (int k = 0; k < s_count && !d; k++) {
            d = same_event(&s_ev[k], &s_incoming[i]);
        }
        for (int k = 0; k < i && !d; k++) {
            d = same_event(&s_incoming[k], &s_incoming[i]);
        }
        if (d) {
            r.dup++;
            continue;
        }
        r.fresh++;
        if (s_incoming[i].rrule.opaque) {
            r.opaque++;
        }
        long day = ical_day_number(&s_incoming[i].start);
        if (!earliest || day < earliest) {
            earliest = day;
        }
        if (day >= today && (!best || day < best)) {
            best = day;
            r.first = s_incoming[i].start;
            r.has_first = true;
        }
    }
    if (!r.has_first && earliest) {
        for (int i = 0; i < total; i++) {
            if (ical_day_number(&s_incoming[i].start) == earliest) {
                r.first = s_incoming[i].start;
                r.has_first = true;
                break;
            }
        }
    }
    if (claimed > total) {
        r.skipped = claimed - total;
    }
    if (out) {
        *out = r;
    }
    return total;
}

svc_cal_err_t svc_calendar_import(const char *path, int *added)
{
    (void)path;                    /* already scanned; s_incoming holds it */
    int n = 0;
    bool hit_cap = false;
    for (int i = 0; i < s_nincoming; i++) {
        bool d = false;
        for (int k = 0; k < s_count && !d; k++) {
            d = same_event(&s_ev[k], &s_incoming[i]);
        }
        if (d) {
            continue;
        }
        if (s_count >= SVC_CAL_MAX_EVENTS) {
            hit_cap = true;
            break;
        }
        s_ev[s_count] = s_incoming[i];
        ical_make_uid(&s_ev[s_count], (unsigned)s_count);
        s_count++;
        n++;
    }
    if (added) {
        *added = n;
    }
    svc_cal_err_t e = n ? save() : SVC_CAL_OK;
    /* The cap biting is not a save failure, but it IS something the person
     * needs told — otherwise the summary promised more than arrived. */
    if (e == SVC_CAL_OK && hit_cap) {
        e = SVC_CAL_FULL;
    }
    return e;
}

bool svc_calendar_export(const char *stem, char *name_out, size_t cap)
{
    if (s_unreadable || s_count == 0) {
        return false;
    }
    char *buf = big_alloc(FILE_MAX);
    if (!buf) {
        return false;
    }
    size_t n = ical_emit_all(s_ev, s_count, buf, FILE_MAX);
    bool ok = n && os_storage_export_file("/sdcard", stem, "ics", buf, n, name_out, cap);
    free(buf);
    return ok;
}

int svc_calendar_prune_count(int days_ago)
{
    long cut = today_number() - days_ago;
    int n = 0;
    for (int i = 0; i < s_count; i++) {
        long last = ical_last_day(&s_ev[i]);
        if (last == 0) {
            continue;          /* still repeating, forever */
        }
        if (last < cut) {
            n++;
        }
    }
    return n;
}

int svc_calendar_prune(int days_ago)
{
    long cut = today_number() - days_ago;
    int n = 0;
    for (int i = 0; i < s_count;) {
        long last = ical_last_day(&s_ev[i]);
        if (last != 0 && last < cut) {
            memmove(&s_ev[i], &s_ev[i + 1], sizeof(ical_event_t) * (size_t)(s_count - i - 1));
            s_count--;
            n++;
        } else {
            i++;
        }
    }
    if (n) {
        save();
    }
    return n;
}

/* --- start ---------------------------------------------------------------- */

void svc_calendar_init(void)
{
    if (s_ev) {
        return;
    }
    s_ev = big_alloc(sizeof(ical_event_t) * SVC_CAL_MAX_EVENTS);
    s_bday = big_alloc(sizeof(bday_t) * MAX_BDAY);
    if (!s_ev) {
        return;
    }

    load();
    svc_calendar_refresh_birthdays();
    os_lock_set_unlock_notifier(on_unlock);
    os_core_add_tick(tick, "calendar");
    birthday_check();                  /* at boot, before anything is locked */
}
