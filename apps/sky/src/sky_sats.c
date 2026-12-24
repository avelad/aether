/*
 * The satellites: their orbits, downloaded from CelesTrak and kept on the
 * card, the passes that follow from them, and the screens that show them.
 *
 * CelesTrak asks for each group once per update at most, and to stop when it
 * says no: nothing is asked again within two hours, neither of an answer nor
 * of a refusal, also after closing the app.
 */
#include "sky_sats.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "os_appdata.h"
#include "os_http.h"
#include "os_i18n.h"
#include "os_metrics.h"
#include "os_time.h"
#include "sky_orbit.h"
#include "sky_radio.h"
#include "sky_ui.h"

#include "sky_i18n_S.inc"

static const char *S(int id)
{
    const char *s = S_STR[os_i18n_lang()][id];
    return s ? s : S_STR[OS_LANG_EN][id];
}

enum { G_VISIBLE, G_WEATHER, G_AMATEUR, GROUPS };
static const char *const GROUP_URL[GROUPS] = {
    "https://celestrak.org/NORAD/elements/gp.php?GROUP=visual&FORMAT=csv",
    "https://celestrak.org/NORAD/elements/gp.php?GROUP=weather&FORMAT=csv",
    "https://celestrak.org/NORAD/elements/gp.php?GROUP=amateur&FORMAT=csv",
};
static const char *const GROUP_FILE[GROUPS] = {"visual.csv", "weather.csv", "amateur.csv"};
static const int GROUP_LONG[GROUPS] = {S_VISIBLE, S_WEATHER_LONG, S_AMATEUR};
#define CSV_MAX (96 * 1024) /* four times what the largest takes */

#define ISS      25544
#define TIANGONG 48274
#define HUBBLE   20580

#define DAYS_ROUGH 7  /* from here on the times are marked as approximate */
#define DAYS_NOTED 3  /* and from here a pass says how far off it is */
#define DAYS_MAX   30 /* neither before nor after is anything worked out */
#define NIGHTS     7  /* that the main ones are looked for */
#define DAYS_ONE   10 /* and one satellite's passes */
#define ROWS_SHOWN 60

/* ------------------------------------------------------------------- state */

/* What a finger does; ACT()'s value has room for these and an index. */
typedef enum {
    DO_GROUP, DO_FILTER, DO_ALL, DO_MIN, DO_ROW, DO_DOWNLOAD, DO_CANCEL, DO_ONE, DO_MODE, DO_AUTO, DO_SEE_ALL, DO_NONE
} do_t;
#define DO(what, i) (((int)(what) << 10) | (i))

static struct {
    bool no_auto, all;
    uint8_t min;   /* index in MIN_ALT */
    uint8_t group;
} s_opt;
static const uint8_t MIN_ALT[4] = {10, 20, 30, 40};

static struct {
    sky_sat_t *sat;
    int n;
    double epoch; /* the newest */
} s_orb[GROUPS];
static int s_loaded;  /* goes up each time the orbits change */

/* What is remembered of the downloads, in "orbits". */
typedef struct {
    int32_t version;
    int32_t status;     /* the last refusal: the server's, or 0 without an answer */
    int64_t got[GROUPS]; /* when each came */
    int64_t retry;      /* not before */
} kept_t;
#define KEPT_FILE    "orbits"
#define KEPT_VERSION 1
#define ASK_AGAIN    7200 /* seconds */
#define NO_ANSWER    900
static kept_t s_kept;

static int s_loading = -1; /* the group being downloaded */
static bool s_offline;     /* the last time there was no network */
static bool s_asked;       /* by itself, since the app opened */
static bool s_quiet;       /* the one under way is that one: nobody waits for it */
static bool s_latest;      /* there was nothing newer to ask for */

typedef struct {
    sky_pass_t p;
    int16_t sat;
    int8_t night;  /* 0 the one looked at, 1 the next... */
    bool rough;    /* too far from the orbit's date */
} row_t;

/* What a list was made for: any change makes another. */
typedef struct {
    int32_t what, group, all, min, loaded, norad;
    int32_t follow, day;
    int32_t lat, lon; /* 1e-5 degrees */
} made_for_t;
typedef struct {
    made_for_t key;
    row_t *row;
    int n;
    bool done;
    double at; /* when it was made */
} list_t;
#define ROWS_MAX 500
static list_t s_list; /* the tab's */
static list_t s_own;  /* one satellite's */

/* The search under way, a little at a time so the screen goes on. */
static struct {
    list_t *to;
    lv_timer_t *timer;
    int group, sat, last;
    int window, windows;
    double a[DAYS_ONE], b[DAYS_ONE], t;
    bool eye, begun;
    float min;
} s_job;

/* The pass on its screen, and the satellite on its own. */
static struct {
    sky_sat_t sat;
    row_t row;
    int group;
    bool eye;      /* what matters is seeing it */
    view_t from;
    bool live;     /* it was drawn passing */
} s_open;
static struct {
    sky_sat_t sat;
    int group;
    enum { ONE_EYE, ONE_ALL, ONE_RADIO } mode;
} s_one;

static struct {
    lv_obj_t *in, *orb, *orb_sub, *dir, *alt, *down, *up, *fact[3], *halo, *name;
    double next; /* what `in` counts down to */
} s_w;

/* ----------------------------------------------------------------- options */

void sats_options_set(uint8_t b)
{
    s_opt.no_auto = b & 1;
    s_opt.all = b & 2;
    s_opt.min = (b >> 2) & 3;
    s_opt.group = ((b >> 4) & 3) < GROUPS ? (b >> 4) & 3 : 0;
}

uint8_t sats_options(void)
{
    return (uint8_t)((s_opt.no_auto ? 1 : 0) | (s_opt.all ? 2 : 0) | (s_opt.min << 2) | (s_opt.group << 4));
}

/* ----------------------------------------------------------------- writing */

/* "NNE": one of sixteen, from the eight there are names for. */
static const char *fmt_dir16(float az, char *out, size_t cap)
{
    const int k = (int)(az / 22.5f + 0.5f) & 15;
    if (!(k & 1)) {
        return fmt_dir((float)k * 22.5f, out, cap);
    }
    const int main_ = (k + 1) / 2 % 2 ? (k - 1) / 2 : (k + 1) / 2; /* N, E, S or W, and then the one between */
    const int other = main_ == (k - 1) / 2 ? (k + 1) / 2 : (k - 1) / 2;
    char a[8];
    char b[8];
    snprintf(out, cap, "%s%s", fmt_dir((float)main_ * 45, a, sizeof a), fmt_dir((float)(other & 7) * 45, b, sizeof b));
    return out;
}

static const char *fmt_at(float alt, float az, char *out, size_t cap) /* "83° ENE" */
{
    char d[16];
    snprintf(out, cap, "%d° %s", (int)(alt + 0.5f), fmt_dir16(az, d, sizeof d));
    return out;
}

/* Hz, with `dec` decimals of a megahertz. */
static const char *fmt_mhz(double hz, int dec, char *out, size_t cap)
{
    const int unit = dec == 4 ? 100 : 1000;
    const int scale = dec == 4 ? 10000 : 1000;
    const long v = (long)(hz / unit + 0.5);
    const char mark = os_i18n_lang() == OS_LANG_EN ? '.' : ',';
    snprintf(out, cap, "%ld%c%0*ld", v / scale, mark, dec, v % scale);
    return out;
}

static const char *fmt_khz(uint32_t khz, char *out, size_t cap) { return fmt_mhz((double)khz * 1000, 3, out, cap); }

static const char *fmt_weekday(double t, char *out, size_t cap) /* "vie 25 dic" */
{
    char w[16];
    char d[24];
    snprintf(out, cap, "%s %s", nth(S(S_WEEKDAYS), sky_weekday(date_of(t)), w, sizeof w), fmt_short(t, d, sizeof d));
    return out;
}

static const char *fmt_seconds(double t, char *out, size_t cap) /* 07:24:30 */
{
    char m[24];
    fmt_clock(floor(t / 60) * 60, m, sizeof m);
    char *pm = strchr(m, ' ');
    const unsigned s = (unsigned)(t - floor(t / 60) * 60) % 60;
    if (pm) {
        *pm = '\0';
    }
    snprintf(out, cap, "%s:%02u%s%s", m, s, pm ? " " : "", pm ? pm + 1 : "");
    return out;
}

/* "en 2 h 24 min" */
static const char *fmt_in(double left, char *out, size_t cap)
{
    char v[32];
    if (left <= 0) {
        snprintf(out, cap, "%s", S(S_NOW));
        return out;
    }
    if (left >= 2 * SKY_DAY) {
        snprintf(out, cap, S(S_IN_DAYS), (int)(left / SKY_DAY));
        return out;
    }
    if (left < 60) {
        snprintf(v, sizeof v, "%d s", (int)left);
    } else {
        fmt_length(left, v, sizeof v);
    }
    snprintf(out, cap, S(S_IN), v);
    return out;
}

static const char *fmt_orbit(double epoch, char *out, size_t cap)
{
    char d[24];
    char c[16];
    fmt_clock(epoch, c, sizeof c);
    const double days = today() - date_of(epoch);
    if (days < 0.5 && days > -0.5) {
        snprintf(out, cap, S(S_ORBIT_TODAY), c);
    } else if (days > 0 && days < 1.5) {
        snprintf(out, cap, S(S_ORBIT_YESTERDAY), c);
    } else {
        snprintf(out, cap, S(S_ORBIT_DAY), fmt_short(epoch, d, sizeof d), c);
    }
    return out;
}

/* The catalogue's names, all in capitals, as people write them. */
static void name_of(const sky_sat_t *s, char *out, size_t cap)
{
    const sky_radio_t *r = sky_radio_of(s->norad);
    if (s->norad == TIANGONG || s->norad == HUBBLE || r) {
        const char *known = s->norad == HUBBLE ? "Hubble" : "Tiangong";
        snprintf(out, cap, "%s", r ? r->name : known);
        return;
    }
    char n[sizeof s->name];
    snprintf(n, sizeof n, "%s", s->name);
    char *rocket = strstr(n, " R/B");
    char *extra = strstr(n, " (");
    if (rocket) {
        *rocket = '\0';
    }
    if (extra && extra != n) {
        *extra = '\0';
    }
    for (char *p = n; *p;) { /* the words of five letters or more */
        size_t k = 0;
        while (p[k] >= 'A' && p[k] <= 'Z') {
            k++;
        }
        for (size_t i = 1; k >= 5 && i < k; i++) {
            p[i] = (char)(p[i] - 'A' + 'a');
        }
        p += k ? k : 1;
    }
    if (rocket) {
        snprintf(out, cap, S(S_ROCKET), n);
    } else {
        snprintf(out, cap, "%s", n);
    }
}

/* -------------------------------------------------------------- the orbits */

static bool wanted(int group, const sky_sat_t *s)
{
    if (group == G_VISIBLE) {
        return true;
    }
    const sky_radio_t *r = sky_radio_of(s->norad);
    return r && r->weather == (group == G_WEATHER);
}

/* False when the text is not a list of orbits: a refusal comes in words. */
static bool orbits_read(int group, const char *csv)
{
    int8_t at[SKY_CSV_COLS];
    if (!sky_csv_header(csv, at)) {
        return false;
    }
    int lines = 0;
    for (const char *p = sky_csv_next(csv); p; p = sky_csv_next(p)) {
        lines++;
    }
    sky_sat_t *sat = lines ? heap_caps_malloc((size_t)lines * sizeof *sat, MALLOC_CAP_SPIRAM) : NULL;
    if (!sat) {
        return false;
    }
    int n = 0;
    double newest = 0;
    for (const char *p = sky_csv_next(csv); p && n < lines; p = sky_csv_next(p)) {
        if (sky_csv_line(p, at, &sat[n]) && wanted(group, &sat[n])) {
            newest = sat[n].epoch > newest ? sat[n].epoch : newest;
            n++;
        }
    }
    if (!n) {
        heap_caps_free(sat);
        return false;
    }
    heap_caps_free(s_orb[group].sat);
    s_orb[group].sat = sat;
    s_orb[group].n = n;
    s_orb[group].epoch = newest;
    s_loaded++;
    return true;
}

static void orbits_load(void)
{
    char *b = heap_caps_malloc(CSV_MAX + 1, MALLOC_CAP_SPIRAM);
    if (os_appdata_read(KEPT_FILE, &s_kept, sizeof s_kept) != (int)sizeof s_kept || s_kept.version != KEPT_VERSION) {
        memset(&s_kept, 0, sizeof s_kept);
        s_kept.version = KEPT_VERSION;
    }
    for (int g = 0; b && g < GROUPS; g++) {
        const int n = os_appdata_read(GROUP_FILE[g], b, CSV_MAX);
        if (n > 0) {
            b[n] = '\0';
            orbits_read(g, b);
        }
        if (!s_orb[g].n) {
            s_kept.got[g] = 0; /* lost: it can be asked for again */
        }
    }
    heap_caps_free(b);
}

static void kept_save(void) { os_appdata_write(KEPT_FILE, &s_kept, sizeof s_kept); }

static bool any_orbits(void) { return s_orb[0].n || s_orb[1].n || s_orb[2].n; }

/* Seconds to wait before asking again; a clock that went back does not count. */
static double must_wait(void)
{
    const double left = (double)s_kept.retry - now_utc();
    return left > 0 && left <= ASK_AGAIN ? left : 0;
}

static bool fresh(int group, double seconds)
{
    const double age = now_utc() - (double)s_kept.got[group];
    return s_orb[group].n && age >= 0 && age < seconds;
}

/* ------------------------------------------------------------ the download */

static void orb_show(void);

static bool on_screen(void)
{
    return (s_view == V_TABS && s_tab == TAB_SATS) || s_view == V_PASS || s_view == V_SAT || s_view == V_SETTINGS;
}

/* The next group after `group` that is worth asking for. */
static void download_from(int group)
{
    group++;
    while (group < GROUPS && fresh(group, ASK_AGAIN)) {
        group++;
    }
    s_loading = -1;
    if (group < GROUPS && os_http_get(GROUP_URL[group], CSV_MAX)) {
        s_loading = group;
    }
}

static void download(void)
{
    s_latest = s_offline = s_quiet = false;
    if (s_loading >= 0 || must_wait() > 0 || !os_time_is_set()) {
        return;
    }
    s_latest = fresh(0, ASK_AGAIN) && fresh(1, ASK_AGAIN) && fresh(2, ASK_AGAIN);
    download_from(-1);
}

static void download_stop(void)
{
    if (s_loading >= 0) {
        os_http_stop();
        s_loading = -1;
    }
}

static void open_again(void);

static void download_ended(bool ok)
{
    if (ok) {
        open_again();
    }
    if (on_screen()) {
        request_render();
    }
}

static void refused(int status, int seconds)
{
    s_kept.status = status;
    s_kept.retry = (int64_t)now_utc() + seconds;
    kept_save();
    s_loading = -1;
    download_ended(false);
}

static void download_tick(void)
{
    if (s_loading < 0) {
        return;
    }
    os_http_t r = {.size = sizeof r};
    if (!os_http_result(&r)) {
        if (r.state == OS_HTTP_E_OFFLINE || r.state == OS_HTTP_IDLE) {
            s_offline = r.state == OS_HTTP_E_OFFLINE && !s_quiet;
            s_loading = -1;
            download_ended(false);
        } else if (r.state == OS_HTTP_E_STATUS) {
            refused(r.status, ASK_AGAIN);
        } else if (r.state != OS_HTTP_BUSY) {
            refused(0, r.state == OS_HTTP_E_TOO_BIG ? ASK_AGAIN : NO_ANSWER);
        }
        return;
    }
    const int g = s_loading;
    if (!orbits_read(g, r.text)) {
        refused(0, ASK_AGAIN);
        return;
    }
    os_appdata_write(GROUP_FILE[g], r.text, r.len);
    s_kept.got[g] = (int64_t)now_utc();
    s_kept.retry = 0;
    kept_save();
    os_http_stop();
    download_from(g);
    if (s_loading < 0) {
        download_ended(true);
    } else if (!s_orb[s_opt.group].n && on_screen()) {
        request_render(); /* how far it has got */
    } else {
        orb_show();
    }
}

/* Only what is already used is kept up to date without asking. */
static void download_by_itself(void)
{
    if (s_asked || s_opt.no_auto || !any_orbits() || !os_time_is_set()) {
        return;
    }
    s_asked = true;
    if (!(fresh(0, SKY_DAY) && fresh(1, SKY_DAY) && fresh(2, SKY_DAY))) {
        download();
        s_latest = false;
        s_quiet = true;
    }
}

/* ------------------------------------------------------------- the search */

static void job_stop(void)
{
    if (s_job.timer) {
        lv_timer_delete(s_job.timer);
        s_job.timer = NULL;
    }
    s_job.to = NULL;
}

static double row_begins(const row_t *r, bool eye) { return eye ? r->p.from : r->p.rise; }
static double row_ends(const row_t *r, bool eye) { return eye ? r->p.to : r->p.set; }

static int by_time(const void *a, const void *b)
{
    const double x = ((const row_t *)a)->p.seen ? ((const row_t *)a)->p.from : ((const row_t *)a)->p.rise;
    const double y = ((const row_t *)b)->p.seen ? ((const row_t *)b)->p.from : ((const row_t *)b)->p.rise;
    return (x > y) - (x < y);
}

static int by_rise(const void *a, const void *b)
{
    const double x = ((const row_t *)a)->p.rise;
    const double y = ((const row_t *)b)->p.rise;
    return (x > y) - (x < y);
}

static bool job_sat_begin(void)
{
    const sky_sat_t *s = &s_orb[s_job.group].sat[s_job.sat];
    if (s_job.group == G_VISIBLE && s_job.to == &s_list && !s_opt.all && s->norad != ISS && s->norad != TIANGONG &&
        s->norad != HUBBLE) {
        return false;
    }
    s_job.t = s_job.a[s_job.window];
    return true;
}

static void job_add(const sky_pass_t *p)
{
    const sky_sat_t *s = &s_orb[s_job.group].sat[s_job.sat];
    const double off = fabs(p->top - s->epoch);
    if (off > DAYS_MAX * SKY_DAY || s_job.to->n >= ROWS_MAX || (s_job.eye && (!p->seen || p->best_alt < s_job.min))) {
        return;
    }
    if (s_job.eye && (p->from > s_job.b[s_job.window] || p->to < s_job.a[s_job.window])) {
        return;
    }
    s_job.to->row[s_job.to->n++] =
        (row_t){.p = *p, .sat = (int16_t)s_job.sat, .night = (int8_t)s_job.window, .rough = off > DAYS_ROUGH * SKY_DAY};
}

static void job_run(lv_timer_t *t)
{
    (void)t;
    const int64_t until = esp_timer_get_time() + 12000;
    while (s_job.sat < s_job.last) {
        if (esp_timer_get_time() > until) {
            return;
        }
        if (!s_job.begun && !job_sat_begin()) {
            s_job.sat++;
            continue;
        }
        s_job.begun = true;
        sky_pass_t p;
        const sky_pass_step_t r = s_job.window < s_job.windows
            ? sky_pass_next(&s_orb[s_job.group].sat[s_job.sat], &s_place, &s_job.t, s_job.b[s_job.window], s_job.min, 8, &p)
            : SKY_PASS_END;
        if (r == SKY_PASS_FOUND) {
            job_add(&p);
        } else if (r == SKY_PASS_END) {
            if (++s_job.window < s_job.windows) {
                s_job.t = s_job.a[s_job.window];
            } else {
                s_job.window = 0;
                s_job.begun = false;
                s_job.sat++;
            }
        }
    }
    list_t *l = s_job.to;
    qsort(l->row, (size_t)l->n, sizeof l->row[0], s_job.eye ? by_time : by_rise);
    l->done = true;
    job_stop();
    if (on_screen()) {
        request_render();
    }
}

/* The dark of the night that begins on a date: from noon to noon. */
static bool dark(double date, double *a, double *b)
{
    static const sky_target_t SUN = {SKY_SUN, 0, 0};
    const double noon = to_utc(date + 12 * HOUR);
    sky_cross_t x[3];
    const int n = sky_alt_crossings(&SUN, SKY_SEEN_SUN, noon, noon + SKY_DAY, &s_place, x, 3);
    if (n == 2 && !x[0].up) {
        *a = x[0].t;
        *b = x[1].t;
        return true;
    }
    *a = noon;
    *b = noon + SKY_DAY;
    return n == 0 && sky_hz(&SUN, noon, &s_place).alt < SKY_SEEN_SUN;
}

/* Starts making `l`, unless it is already what it has to be. */
static void list_make(list_t *l, int group, int sat, bool eye)
{
    made_for_t k;
    memset(&k, 0, sizeof k);
    k.what = eye;
    k.group = group;
    k.all = l == &s_list && s_opt.all;
    k.min = s_opt.min;
    k.loaded = s_loaded;
    k.norad = sat < 0 ? 0 : s_orb[group].sat[sat].norad;
    k.follow = s_follow;
    k.lat = (int32_t)(s_place.lat * 1e5f);
    k.lon = (int32_t)(s_place.lon * 1e5f);
    const double day = eye ? night_date() : s_day;
    k.day = (int32_t)(day / SKY_DAY);
    const bool same = memcmp(&k, &l->key, sizeof k) == 0;
    const bool aged = l->done && fabs(now_utc() - l->at) > 6 * HOUR && s_follow; /* what follows runs out */
    if (same && !aged && (l->done || s_job.to == l)) {
        return;
    }
    job_stop();
    l->key = k;
    l->n = 0;
    l->done = false;
    l->at = now_utc();
    if (!l->row) {
        l->row = heap_caps_malloc(ROWS_MAX * sizeof l->row[0], MALLOC_CAP_SPIRAM);
    }
    if (!l->row) {
        l->done = true;
        return;
    }
    memset(&s_job, 0, sizeof s_job);
    s_job.to = l;
    s_job.group = group;
    s_job.sat = sat < 0 ? 0 : sat;
    s_job.last = sat < 0 ? s_orb[group].n : sat + 1;
    s_job.eye = eye;
    s_job.min = MIN_ALT[s_opt.min];
    const double now = s_follow ? now_utc() : -1e18;
    if (eye) {
        int nights = l == &s_own ? DAYS_ONE : NIGHTS;
        nights = l == &s_list && s_opt.all ? 1 : nights;
        for (int i = 0; i < nights; i++) {
            double a;
            double b;
            const bool any = dark(day + i * SKY_DAY, &a, &b);
            a = a < now ? now : a;
            /* An empty one keeps its place: a row's `night` is its window. */
            s_job.a[i] = a;
            s_job.b[i] = any && b > a ? b : a;
        }
        s_job.windows = nights;
    } else {
        s_job.a[0] = s_follow ? now : to_utc(s_day);
        s_job.b[0] = s_job.a[0] + (l == &s_own ? DAYS_ONE : 1) * SKY_DAY;
        s_job.windows = 1;
    }
    s_job.timer = lv_timer_create(job_run, 20, NULL);
}

/* The orbits changed under the pass on the screen: the same one, again. */
static void open_again(void)
{
    if (s_view != V_PASS && s_view != V_SAT) {
        return;
    }
    const int32_t norad = s_view == V_PASS ? s_open.sat.norad : s_one.sat.norad;
    for (int i = 0; i < s_orb[s_opt.group].n; i++) {
        const sky_sat_t *s = &s_orb[s_opt.group].sat[i];
        if (s->norad == s_one.sat.norad) {
            s_one.sat = *s;
        }
        if (s_view != V_PASS || s->norad != norad) {
            continue;
        }
        sky_pass_t p;
        double t = s_open.row.p.top - 1200;
        if (sky_pass_next(s, &s_place, &t, s_open.row.p.top + 1200, 0, 1000, &p) == SKY_PASS_FOUND &&
            (p.seen || !s_open.eye)) {
            s_open.sat = *s;
            s_open.row.p = p;
            s_open.row.rough = fabs(p.top - s->epoch) > DAYS_ROUGH * SKY_DAY;
        }
    }
}

/* ------------------------------------------------------- what is on screens */

static lv_obj_t *sat_icon(lv_obj_t *parent, int size, uint32_t bg)
{
    sky_pic_t p;
    lv_obj_t *o = picture(parent, size, size, bg, &p);
    const float m = (float)size / 2;
    sky_icon(&p, m, m, (float)size, SKY_IC_SAT, C_SHOWER, 0);
    return o;
}

static void orb_text(double epoch, char *a, size_t na, char *b, size_t nb)
{
    char v[32];
    fmt_orbit(epoch, a, na);
    b[0] = '\0';
    if (s_loading >= 0) {
        snprintf(b, nb, S(S_LOADING_SHORT), s_loading + 1, GROUPS);
    } else if (s_offline) {
        snprintf(b, nb, "%s", S(S_NO_NET));
    } else if (must_wait() > 0) {
        snprintf(b, nb, S(S_RETRY_AT), fmt_clock((double)s_kept.retry, v, sizeof v));
    } else if (s_latest) {
        snprintf(b, nb, "%s", S(S_LATEST));
    }
}

static double s_orb_epoch;
static double s_orb_off; /* days from the orbit to the pass on the screen */

static void orb_show(void)
{
    if (!s_w.orb) {
        return;
    }
    char a[64];
    char b[96];
    orb_text(s_orb_epoch, a, sizeof a, b, sizeof b);
    if (!b[0] && s_orb_off >= DAYS_NOTED) {
        snprintf(b, sizeof b, S(S_APPROX), (int)s_orb_off);
    }
    set_text(s_w.orb, a);
    set_text(s_w.orb_sub, b);
    lv_obj_set_hidden(s_w.orb_sub, !b[0]);
}

/* How old the orbits are, and the button for new ones. */
static void orb_bar(lv_obj_t *parent, double epoch, double off)
{
    s_orb_epoch = epoch;
    s_orb_off = off;
    lv_obj_t *c = card(parent, C_NOTE, 6, 6, 0);
    lv_obj_t *r = row(c, 12);
    lv_obj_set_style_pad_left(r, 12, LV_PART_MAIN);
    const bool old = fabs(now_utc() - epoch) >= DAYS_ROUGH * SKY_DAY;
    lv_obj_t *d = box(r, old ? C_WARN : C_GOOD, 7);
    lv_obj_set_size(d, 14, 14);
    lv_obj_t *k = grow_col(r, 2);
    s_w.orb = wrap_text(k, "", F20, C_TEXT);
    s_w.orb_sub = wrap_text(k, "", F20, C_DIM);
    int what = s_offline ? S_RETRY : S_UPDATE;
    what = s_loading >= 0 ? S_CANCEL : what;
    chip(r, NULL, S(what), F20, false, A_SAT, DO(s_loading >= 0 ? DO_CANCEL : DO_DOWNLOAD, 0));
    orb_show();
}

static void group_row(lv_obj_t *parent)
{
    static const int NAME[GROUPS] = {S_VISIBLE, S_WEATHER, S_AMATEUR};
    lv_obj_t *r = row(parent, 8);
    for (int i = 0; i < GROUPS; i++) {
        lv_obj_set_style_pad_hor(chip(r, NULL, S(NAME[i]), F20, i == s_opt.group, A_SAT, DO(DO_GROUP, i)), 16, LV_PART_MAIN);
    }
    lv_obj_t *gap = row(r, 0);
    lv_obj_set_width(gap, 1);
    lv_obj_set_flex_grow(gap, 1);
    const bool on = s_opt.min || (s_opt.all && s_opt.group == G_VISIBLE);
    lv_obj_t *b = chip(r, AETHER_SYM_SORT, NULL, F20, on, A_SAT, DO(DO_FILTER, 0));
    lv_obj_set_width(b, OS_CHIP_H);
    lv_obj_set_style_pad_hor(b, 0, LV_PART_MAIN);
}

static void group_title(lv_obj_t *parent, const char *s, const char *right)
{
    lv_obj_t *r = row(parent, 12);
    lv_obj_set_style_pad_hor(r, 4, LV_PART_MAIN);
    fit_text(r, s, F20, C_SUN);
    if (right) {
        text(r, right, F20, C_DIM);
    }
}

static void pass_row(lv_obj_t *c, int i, const char *name, const char *sub, float alt, float az, bool hot)
{
    char s[32];
    if (lv_obj_get_child_count(c)) {
        rule_above(c);
    }
    lv_obj_t *r = row(c, 14);
    lv_obj_set_height(r, s_wide ? 76 : 84);
    lv_obj_set_clickable(r, true);
    lv_obj_add_event_cb(r, act_cb, LV_EVENT_CLICKED, ACT(A_SAT, DO(DO_ROW, i)));
    lv_obj_t *d = box(r, hot ? C_SUN : C_SHOWER, 6);
    lv_obj_set_size(d, 12, 12);
    lv_obj_t *k = grow_col(r, 2);
    fit_text(row(k, 0), name, F26, C_TEXT);
    fit_text(row(k, 0), sub, F20, C_DIM);
    k = col(r, 2);
    lv_obj_set_width(k, 56);
    lv_obj_set_flex_align(k, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    snprintf(s, sizeof s, "%d°", (int)(alt + 0.5f));
    text(k, s, F26, C_TEXT);
    text(k, fmt_dir16(az, s, sizeof s), F20, C_DIM);
    text(r, AETHER_SYM_CHEVRON, &aether_icons_28, C_DIM);
}

/* "18:24 – 18:27 · ESE a SSE", with the frequency instead for the radio. */
static void row_sub(const row_t *r, bool eye, const sky_radio_t *radio, char *out, size_t cap)
{
    char v[48];
    char a[16];
    char b[16];
    fmt_range(row_begins(r, eye), row_ends(r, eye), v, sizeof v);
    const char *about = r->rough ? "≈ " : "";
    if (radio) {
        char f[24];
        const sky_line_t *l = &radio->line[0];
        fmt_khz(l->down_to ? (l->down + l->down_to) / 2 : l->down, f, sizeof f);
        snprintf(out, cap, "%s%s · %s MHz", about, v, f);
        return;
    }
    fmt_dir16(eye ? r->p.from_az : r->p.az_rise, a, sizeof a);
    fmt_dir16(eye ? r->p.to_az : r->p.az_set, b, sizeof b);
    if (strcmp(a, b) == 0) {
        snprintf(out, cap, "%s%s · %s", about, v, a);
        return;
    }
    char d[40];
    snprintf(d, sizeof d, S(S_TO), a, b);
    snprintf(out, cap, "%s%s · %s", about, v, d);
}

static void next_card(lv_obj_t *parent, const row_t *r, int i)
{
    char s[200];
    char v[40];
    char w[40];
    char x[40];
    const bool eye = s_opt.group == G_VISIBLE;
    const sky_sat_t *sat = &s_orb[s_opt.group].sat[r->sat];
    lv_obj_t *c = card(parent, C_COOL, 20, 16, 10);
    lv_obj_set_clickable(c, true);
    lv_obj_add_event_cb(c, act_cb, LV_EVENT_CLICKED, ACT(A_SAT, DO(DO_ROW, i)));
    lv_obj_t *h = row(c, 16);
    sat_icon(h, 44, C_COOL);
    lv_obj_t *k = grow_col(h, 2);
    fit_text(row(k, 0), S(eye ? S_NEXT_EYE : S_NEXT), F20, C_SHOWER);
    name_of(sat, s, sizeof s);
    fit_text(row(k, 0), s, F32, C_TEXT);
    s_w.next = row_begins(r, eye);
    s_w.in = text(h, fmt_in(s_w.next - now_utc(), v, sizeof v), F26, C_SUN);
    if (eye) {
        char t0[16];
        char t1[16];
        fmt_clock(r->p.from, t0, sizeof t0);
        fmt_clock(r->p.to, t1, sizeof t1);
        fmt_at(r->p.from_alt, r->p.from_az, v, sizeof v);
        fmt_at(r->p.best_alt, r->p.best_az, w, sizeof w);
        if (r->p.best_alt - r->p.from_alt < 1) { /* it only goes down */
            snprintf(s, sizeof s, S(S_NEXT_EYE_DOWN), t0, v, t1);
        } else {
            snprintf(s, sizeof s, S(S_NEXT_EYE_LINE), t0, v, w, t1);
        }
    } else {
        char a[16];
        char b[16];
        const sky_radio_t *radio = sky_radio_of(sat->norad);
        fmt_range(r->p.rise, r->p.set, v, sizeof v);
        snprintf(s, sizeof s, S(S_NEXT_LINE), v, fmt_dir16(r->p.az_rise, a, sizeof a), fmt_dir16(r->p.az_set, b, sizeof b),
            fmt_at(r->p.alt, r->p.az, w, sizeof w));
        if (radio) {
            const sky_line_t *l = &radio->line[0];
            const size_t n = strlen(s);
            fmt_khz(l->down_to ? (l->down + l->down_to) / 2 : l->down, x, sizeof x);
            snprintf(s + n, sizeof s - n, " ");
            snprintf(s + n + 1, sizeof s - n - 1, S(S_SENDS_ON), x);
        }
    }
    wrap_text(c, s, F20, C_DIM);
}

/* A card that says something, with a drawing beside it. */
static lv_obj_t *say(lv_obj_t *parent, const char *sym, const char *title, const char *body, uint32_t bg)
{
    lv_obj_t *c = card(parent, bg, 20, 16, 16);
    lv_obj_t *r = row(c, 16);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    if (sym) {
        text(r, sym, &aether_icons_40, C_WARN);
    } else {
        sky_pic_t p;
        picture(r, 40, 40, bg, &p);
        sky_icon(&p, 20, 20, 40, SKY_IC_MOON, C_MOON, 60);
    }
    lv_obj_t *k = grow_col(r, 4);
    wrap_text(k, title, F26, C_TEXT);
    wrap_text(k, body, F20, C_DIM);
    return c;
}

/* ------------------------------------------------------------ nothing to show */

static double group_age(void) /* days */
{
    return (now_utc() - s_orb[s_opt.group].epoch) / SKY_DAY;
}

static bool sats_gate(lv_obj_t *page)
{
    char s[256];
    char v[48];
    char w[24];
    if (!os_time_is_set()) {
        lv_obj_t *o = notice(page, AETHER_SYM_CLOCK, C_WARN, S(S_NO_TIME), S(S_NO_TIME_SUB), NULL);
        big_button(o, S(S_USE_GPS), true, A_GPS, 0);
        return true;
    }
    const bool none = !s_orb[s_opt.group].n;
    if (!none && group_age() <= DAYS_MAX) {
        return false;
    }
    if (s_loading >= 0) {
        snprintf(s, sizeof s, S(S_LOADING_SUB), S(GROUP_LONG[s_loading]), s_loading + 1, GROUPS);
        lv_obj_t *o = notice(page, AETHER_SYM_UPDATE, C_SHOWER, S(S_LOADING), s, NULL);
        lv_obj_t *bar = lv_bar_create(o);
        lv_obj_set_size(bar, 420, 12);
        lv_bar_set_range(bar, 0, GROUPS * 2);
        lv_bar_set_value(bar, s_loading * 2 + 1, LV_ANIM_OFF);
        lv_obj_set_style_bg_color(bar, lv_color_hex(C_BTN), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_bg_color(bar, lv_color_hex(C_SUN), LV_PART_INDICATOR);
        big_button(o, S(S_CANCEL), false, A_SAT, DO(DO_CANCEL, 0));
    } else if (must_wait() > 0) {
        fmt_clock((double)s_kept.retry, w, sizeof w);
        if (s_kept.status) {
            snprintf(s, sizeof s, S(S_ERROR_STATUS), s_kept.status, w);
        } else {
            snprintf(s, sizeof s, S(S_ERROR_NONE), w);
        }
        lv_obj_t *o = notice(page, AETHER_SYM_WARNING, C_WARN, S(S_ERROR), s, NULL);
        snprintf(s, sizeof s, S(S_RETRY_AT), w);
        big_button(o, s, false, A_SAT, DO(DO_NONE, 0));
    } else if (s_offline) {
        lv_obj_t *o = notice(page, AETHER_SYM_WIFI_0, C_WARN, S(S_NO_NET), S(S_NO_NET_SUB), NULL);
        big_button(o, S(S_RETRY), true, A_SAT, DO(DO_DOWNLOAD, 0));
    } else if (none) {
        lv_obj_t *disc;
        lv_obj_t *o = notice(page, NULL, 0, S(S_MISSING), S(S_MISSING_SUB), &disc);
        lv_obj_center(sat_icon(disc, 56, C_CARD));
        big_button(o, S(S_DOWNLOAD), true, A_SAT, DO(DO_DOWNLOAD, 0));
    } else {
        char t[64];
        snprintf(t, sizeof t, S(S_OLD), (int)group_age());
        fmt_short(s_orb[s_opt.group].epoch, v, sizeof v);
        snprintf(s, sizeof s, S(S_TOO_OLD_SUB), v);
        lv_obj_t *o = notice(page, AETHER_SYM_CLOCK, C_WARN, t, s, NULL);
        big_button(o, S(S_DOWNLOAD), true, A_SAT, DO(DO_DOWNLOAD, 0));
    }
    return true;
}

/* ---------------------------------------------------------------- the tab */

static int next_row(const list_t *l, bool eye)
{
    if (!s_follow) {
        return -1;
    }
    const double now = now_utc();
    for (int i = 0; i < l->n; i++) {
        if (row_ends(&l->row[i], eye) > now) {
            return i;
        }
    }
    return -1;
}

/* The passes of the night looked at, or of the ones after it. */
static int rows(lv_obj_t *parent, const list_t *l, bool later, int *left_out)
{
    char s[96];
    char n[48];
    const bool eye = s_opt.group == G_VISIBLE;
    const double now = now_utc();
    lv_obj_t *c = NULL;
    int shown = 0;
    for (int i = 0; i < l->n; i++) {
        const row_t *r = &l->row[i];
        const sky_sat_t *sat = &s_orb[s_opt.group].sat[r->sat];
        if ((r->night > 0) != later || (s_follow && row_ends(r, eye) <= now)) {
            continue;
        }
        if (shown >= ROWS_SHOWN) {
            (*left_out)++;
            continue;
        }
        c = c ? c : card(parent, C_CARD, 20, 0, 0);
        name_of(sat, n, sizeof n);
        if (later) {
            char d[32];
            char v[48];
            fmt_range(r->p.from, r->p.to, v, sizeof v);
            snprintf(s, sizeof s, "%s%s, %s", r->rough ? "≈ " : "", fmt_weekday(r->p.from, d, sizeof d), v);
        } else {
            row_sub(r, eye, eye ? NULL : sky_radio_of(sat->norad), s, sizeof s);
        }
        pass_row(c, i, n, s, eye ? r->p.best_alt : r->p.alt, eye ? r->p.best_az : r->p.az, false);
        shown++;
    }
    return shown;
}

static int count_first(const list_t *l, bool eye)
{
    int n = 0;
    for (int i = 0; i < l->n; i++) {
        n += l->row[i].night == 0 && (!s_follow || row_ends(&l->row[i], eye) > now_utc());
    }
    return n;
}

static void first_title(lv_obj_t *parent, int n)
{
    char t[64];
    char s[128];
    char d[32];
    const bool eye = s_opt.group == G_VISIBLE;
    if (!s_follow) {
        fmt_short(to_utc(s_day + 12 * HOUR), d, sizeof d);
        snprintf(t, sizeof t, eye ? S(S_NIGHT_OF) : "%s", d);
    } else {
        snprintf(t, sizeof t, "%s", S(eye ? S_TONIGHT : S_24H));
    }
    if (eye && s_opt.all && n > 1) {
        snprintf(s, sizeof s, S(S_PASSES_OVER), t, n, MIN_ALT[s_opt.min]);
        group_title(parent, s, NULL);
    } else {
        group_title(parent, t, S(S_TOP_HEIGHT));
    }
}

static void tab_lists(lv_obj_t *left, lv_obj_t *right)
{
    char s[128];
    const bool eye = s_opt.group == G_VISIBLE;
    const list_t *l = &s_list;
    if (!l->done) {
        wrap_text(right, S(S_COMPUTING), F26, C_DIM);
        return;
    }
    int more = 0;
    const int n = count_first(l, eye);
    if (n) {
        first_title(right, n);
        rows(right, l, false, &more);
    } else if (eye) {
        lv_obj_t *c = say(left, NULL, S(S_NO_PASS_EYE), S(s_opt.all ? S_NO_PASS_ALL_SUB : S_NO_PASS_EYE_SUB), C_CARD);
        if (!s_opt.all) {
            wide_button(c, S(S_SEE_ALL), false, A_SAT, DO(DO_SEE_ALL, 0));
        }
    } else {
        say(left, NULL, S(S_NO_PASS), S(S_NO_PASS_SUB), C_CARD);
    }
    if (l->n > 0 && l->row[l->n - 1].night > 0) {
        group_title(right, S(S_NEXT_NIGHTS), n ? NULL : S(S_TOP_HEIGHT));
        rows(right, l, true, &more);
    }
    if (more) {
        snprintf(s, sizeof s, S(S_MORE), more);
        wrap_text(right, s, F20, C_DIM);
    }
}

/* Left and right, or one under the other; what is old goes at the end of
 * the first. The second scrolls. */
static void two_columns(lv_obj_t *page, lv_obj_t **left, lv_obj_t **right)
{
    if (!s_wide) {
        *left = col(page, 16);
        *right = scroller(page, 12);
        return;
    }
    lv_obj_t *r = row(page, 20);
    lv_obj_set_flex_grow(r, 1);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_t *a = col(r, 12);
    lv_obj_set_width(a, (s_cw - 20) * 48 / 100);
    lv_obj_set_height(a, lv_pct(100));
    *left = scroller(a, 12);
    lv_obj_t *b = grow_col(r, 0);
    lv_obj_set_height(b, lv_pct(100));
    *right = scroller(b, 12);
}

/* Where the bar with the orbits' age goes. */
static lv_obj_t *under(lv_obj_t *page, lv_obj_t *left) { return s_wide ? lv_obj_get_parent(left) : page; }

void sats_tab(lv_obj_t *page)
{
    download_by_itself();
    if (sats_gate(page)) {
        return;
    }
    char t[64];
    const bool eye = s_opt.group == G_VISIBLE;
    lv_obj_t *left;
    lv_obj_t *right;
    two_columns(page, &left, &right);
    group_row(left);
    const double noon = to_utc(s_day + 12 * HOUR);
    if (fabs(noon - s_orb[s_opt.group].epoch) > DAYS_MAX * SKY_DAY) {
        say(left, AETHER_SYM_CALENDAR, S(S_FAR), S(S_FAR_SUB), C_CARD);
    } else {
        list_make(&s_list, s_opt.group, -1, eye);
        if (group_age() >= DAYS_ROUGH) {
            snprintf(t, sizeof t, S(S_OLD), (int)group_age());
            say(left, AETHER_SYM_WARNING, t, S(S_OLD_SUB), C_WARM);
        }
        const int next = s_list.done ? next_row(&s_list, eye) : -1;
        const bool tonight = next >= 0 && s_list.row[next].night == 0;
        if (tonight && group_age() < DAYS_ROUGH && (s_wide || !(eye && s_opt.all))) {
            next_card(left, &s_list.row[next], next);
        }
        tab_lists(left, right);
    }
    orb_bar(under(page, left), s_orb[s_opt.group].epoch, 0);
}

/* ------------------------------------------------------------ what to show */

static void option(lv_obj_t *c, const char *name, const char *sub, bool on, int v)
{
    lv_obj_t *r = row(c, 18);
    lv_obj_set_height(r, OS_ROW_MIN);
    lv_obj_set_clickable(r, true);
    lv_obj_add_event_cb(r, act_cb, LV_EVENT_CLICKED, ACT(A_SAT, DO(DO_ALL, v)));
    radio_dot(r, on);
    lv_obj_t *k = grow_col(r, 2);
    text(k, name, F26, C_TEXT);
    fit_text(row(k, 0), sub, F20, C_DIM);
}

void sats_show(lv_obj_t *page)
{
    char s[96];
    lv_obj_t *a;
    lv_obj_t *b;
    heading(page, S(S_SHOW), NULL);
    split(scroller(page, 16), (s_cw - 20) / 2, &a, &b);
    if (s_opt.group == G_VISIBLE) {
        lv_obj_t *c = card(a, C_CARD, 20, 0, 0);
        option(c, S(S_MAIN), S(S_MAIN_SUB), !s_opt.all, 0);
        rule_above(c);
        snprintf(s, sizeof s, S(S_ALL_SUB), s_orb[G_VISIBLE].n);
        option(c, S(S_ALL), s, s_opt.all, 1);
    } else {
        b = a;
    }
    lv_obj_t *c = card(b, C_CARD, 20, 16, 12);
    text(c, S(S_MIN_ALT), F26, C_TEXT);
    wrap_text(c, S(S_MIN_ALT_SUB), F20, C_DIM);
    lv_obj_t *r = row(c, 10);
    for (int i = 0; i < 4; i++) {
        snprintf(s, sizeof s, "%d°", MIN_ALT[i]);
        lv_obj_set_flex_grow(chip(r, NULL, s, F20, i == s_opt.min, A_SAT, DO(DO_MIN, i)), 1);
    }
}

/* ---------------------------------------------------------------- one pass */

static bool passing(void)
{
    const double now = now_utc();
    return now >= row_begins(&s_open.row, s_open.eye) && now < row_ends(&s_open.row, s_open.eye);
}

static sky_look_t look_at(double t)
{
    sky_eci_t e;
    if (!sky_sat_at(&s_open.sat, t, &e)) {
        return (sky_look_t){-90, 0, 0};
    }
    return sky_look(&e, t, &s_place);
}

static bool spot_at(double t, float *x, float *y)
{
    const sky_look_t l = look_at(t);
    return map_spot((sky_hz_t){l.alt > 0 ? l.alt : 0.01f, l.az}, x, y);
}

static void track(double a, double b, bool solid)
{
    enum { STEPS = 60 };
    float x0 = 0;
    float y0 = 0;
    float to_dot = 0;
    for (int i = 0; i <= STEPS; i++) {
        float x;
        float y;
        spot_at(a + (b - a) * i / STEPS, &x, &y);
        const float length = i ? sqrtf((x - x0) * (x - x0) + (y - y0) * (y - y0)) : 0;
        if (solid) {
            if (i) {
                sky_line(&s_live.pic, x0, y0, x, y, 6, C_SUN, 1);
                map_take((int)(x < x0 ? x : x0) - 3, (int)(y < y0 ? y : y0) - 3, (int)(x > x0 ? x : x0) + 3,
                    (int)(y > y0 ? y : y0) + 3);
            }
        } else {
            for (; i && to_dot < length; to_dot += 10) {
                const float f = to_dot / length;
                sky_disc(&s_live.pic, x0 + (x - x0) * f, y0 + (y - y0) * f, 1.8f, C_SHOWER, 0.85f);
            }
            to_dot -= length;
            to_dot = to_dot < 0 ? 0 : to_dot;
        }
        x0 = x;
        y0 = y;
    }
}

/* Which way it goes, near the end. */
static void arrow(double a, double b)
{
    float x0;
    float y0;
    float x1;
    float y1;
    const double at = a + (b - a) * 0.85;
    spot_at(at, &x0, &y0);
    spot_at(at + (b - a) * 0.05, &x1, &y1);
    const float d = sqrtf((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0));
    if (d < 1) {
        return;
    }
    const float ux = (x1 - x0) / d;
    const float uy = (y1 - y0) / d;
    for (int k = -1; k <= 1; k += 2) {
        const float side = (float)k * 11;
        sky_line(&s_live.pic, x1, y1, x1 - ux * 13 - uy * side, y1 - uy * 13 + ux * side, 6, C_SUN, 1);
    }
}

static void pass_map(lv_obj_t *parent, int z)
{
    const row_t *r = &s_open.row;
    const double a = row_begins(r, s_open.eye);
    const double b = row_ends(r, s_open.eye);
    const double t = s_open.live ? now_utc() : (a + b) / 2;
    char v[24];
    float x;
    float y;
    map_create(parent, z);
    map_ground(t);
    map_stars(t, false);
    if (s_open.eye) {
        track(r->p.rise, r->p.set, false);
    }
    track(a, b, true);
    arrow(a, b);
    if (s_open.live) {
        s_w.halo = box(s_live.labels, 0xffffff, 20);
        lv_obj_set_size(s_w.halo, 40, 40);
        lv_obj_set_style_bg_opa(s_w.halo, LV_OPA_30, LV_PART_MAIN);
        lv_obj_t *d = box(s_w.halo, 0xffffff, 10);
        lv_obj_set_size(d, 20, 20);
        lv_obj_center(d);
    } else {
        for (int i = 0; i < 2; i++) {
            spot_at(i ? b : a, &x, &y);
            sky_disc(&s_live.pic, x, y, 6, C_SUN, 1);
            /* The end's goes only where it is not on top of the start's. */
            map_name(fmt_clock(i ? b : a, v, sizeof v), x, y, 8, 0xffffff, i == 0 || b - a > 150);
        }
    }
    map_stars(t, true);
}

static void eye_legend(lv_obj_t *parent)
{
    lv_obj_t *r = row(parent, 10);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_size(box(r, C_SUN, 3), 36, 6);
    text(r, S(S_SEEN), F20, C_DIM);
    for (int i = 0; i < 4; i++) {
        lv_obj_set_size(box(r, C_SHOWER, 2), 4, 4);
    }
    text(r, S(S_UNSEEN), F20, C_DIM);
}

static lv_obj_t *fact_at(lv_obj_t *r, int name, double t, const char *sub, bool hot)
{
    char v[24];
    lv_obj_t *c = fact(r, S(name), fmt_clock(t, v, sizeof v), sub, hot);
    lv_obj_t *last = lv_obj_get_child(c, 2);
    return lv_obj_get_child(last, 0);
}

static void time_row(lv_obj_t *c, int name, const char *mid, double t, bool hot)
{
    char v[40];
    if (lv_obj_get_child_count(c)) {
        rule_above(c);
    }
    lv_obj_t *r = row(c, 12);
    lv_obj_set_height(r, 52);
    fit_text(r, S(name), F20, hot ? C_SUN : C_DIM);
    text(r, mid, F20, C_DIM);
    lv_obj_t *l = text(r, fmt_seconds(t, v, sizeof v), F26, hot ? C_SUN : C_TEXT);
    lv_obj_set_width(l, strlen(v) > 8 ? 150 : 110);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
}

static void pass_times(lv_obj_t *parent)
{
    char s[24];
    const sky_pass_t *p = &s_open.row.p;
    lv_obj_t *c = card(parent, C_CARD, 20, 4, 0);
    time_row(c, S_OVER_HORIZON, fmt_dir16(p->az_rise, s, sizeof s), p->rise, false);
    snprintf(s, sizeof s, "%d km", (int)(p->km + 0.5f));
    time_row(c, S_NEAREST, s, p->top, true);
    time_row(c, S_SETS, fmt_dir16(p->az_set, s, sizeof s), p->set, false);
}

/* The frequency moved by how fast it comes, Hz. */
static double doppler(uint32_t khz, double t)
{
    return -(double)khz * 1000 * (double)sky_sat_away(&s_open.sat, t, &s_place) / 299792458.0;
}

static void doppler_card(lv_obj_t *parent, uint32_t khz)
{
    static const int NAME[3] = {S_AT_RISE, S_AT_TOP, S_AT_SET};
    const double when[3] = {s_open.row.p.rise, s_open.row.p.top, s_open.row.p.set};
    char s[64];
    char v[24];
    lv_obj_t *c = card(parent, C_CARD, 20, 12, 8);
    snprintf(s, sizeof s, S(S_DOPPLER), fmt_khz(khz, v, sizeof v));
    wrap_text(c, s, F20, C_DIM);
    lv_obj_t *r = row(c, 8);
    for (int i = 0; i < 3; i++) {
        const float d = (float)doppler(khz, when[i]) / 1000;
        lv_obj_t *k = grow_col(r, 2);
        fit_text(row(k, 0), S(NAME[i]), F20, C_DIM);
        snprintf(s, sizeof s, "%s%s kHz", d >= 0.05f ? "+" : "", fmt_num(d, 1, v, sizeof v));
        text(k, s, F26, C_TEXT);
    }
}

static void frequencies(lv_obj_t *parent, const sky_radio_t *r)
{
    static const int KIND[SKY_TX_KINDS] = {S_TX_REPEATER, S_TX_LINEAR, S_TX_TELEMETRY, S_TX_BEACON, S_TX_APRS, S_TX_SSTV,
        S_TX_VOICE, S_TX_LRPT, S_TX_LRPT_2, S_TX_HRPT, S_TX_XBAND};
    char s[96];
    char v[24];
    char w[32];
    lv_obj_t *c = card(parent, C_CARD, 20, 0, 0);
    for (int i = 0; i < SKY_RADIO_LINES && r->line[i].down; i++) {
        const sky_line_t *l = &r->line[i];
        if (i) {
            rule_above(c);
        }
        lv_obj_t *k = row(c, 10);
        lv_obj_set_style_pad_ver(k, 12, LV_PART_MAIN);
        lv_obj_t *g = grow_col(k, 2);
        wrap_text(g, S(KIND[l->kind]), F26, C_TEXT);
        snprintf(s, sizeof s, "%s", l->mode);
        if (l->up && l->up != l->down) {
            const size_t n = strlen(s);
            fmt_khz(l->up, v, sizeof v);
            snprintf(s + n, sizeof s - n, " · ");
            snprintf(s + strlen(s), sizeof s - strlen(s), S(S_UPLINK), v);
            if (l->up_to) {
                snprintf(s + strlen(s), sizeof s - strlen(s), "–%s", fmt_khz(l->up_to, v, sizeof v));
            }
        }
        wrap_text(g, s, F20, C_DIM);
        g = col(k, 0);
        lv_obj_set_width(g, LV_SIZE_CONTENT);
        lv_obj_set_flex_align(g, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
        text(g, fmt_khz(l->down, v, sizeof v), F26, i ? C_TEXT : C_SUN);
        if (l->down_to) {
            snprintf(w, sizeof w, "–%s", fmt_khz(l->down_to, v, sizeof v));
            text(g, w, F26, i ? C_TEXT : C_SUN);
        }
        text(k, "MHz", F20, C_DIM);
    }
}

static uint32_t middle(uint32_t a, uint32_t b) { return b ? (a + b) / 2 : a; }

static lv_obj_t *tune_card(lv_obj_t *parent, int name, uint32_t khz, const char *mode)
{
    char s[64];
    char v[24];
    lv_obj_t *c = card(parent, C_CARD, 20, 12, 4);
    lv_obj_t *r = row(c, 12);
    fit_text(r, S(name), F20, C_SUN);
    snprintf(s, sizeof s, S(S_NOMINAL), fmt_khz(khz, v, sizeof v));
    text(r, s, F20, C_DIM);
    r = row(c, 10);
    lv_obj_t *l = text(r, "", &aether_display_48, C_TEXT);
    text(r, "MHz", F20, C_DIM);
    lv_obj_t *m = fit_text(r, mode, F20, C_DIM);
    lv_obj_set_style_text_align(m, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    return l;
}

static void tune(lv_obj_t *parent, const sky_radio_t *radio)
{
    const sky_line_t *l = &radio->line[0];
    char s[64];
    char v[16];
    s_w.down = tune_card(parent, S_LISTEN, middle(l->down, l->down_to), l->mode);
    if (l->up) {
        snprintf(s, sizeof s, "%s", l->mode);
        if (l->tone) {
            snprintf(s, sizeof s, S(S_TONE), l->mode, fmt_num(67, 1, v, sizeof v));
        }
        s_w.up = tune_card(parent, S_TRANSMIT, middle(l->up, l->up_to), s);
    }
    wrap_text(parent, S(l->up ? S_DOPPLER_NOTE_TX : S_DOPPLER_NOTE), F20, C_DIM);
}

static void look_card(lv_obj_t *parent)
{
    lv_obj_t *c = card(parent, C_WARM, 20, 12, 2);
    text(c, S(S_LOOK_NOW), F20, C_SUN);
    for (int i = 0; i < 2; i++) {
        lv_obj_t *r = row(c, 0);
        lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_t *a = text(r, i ? S(S_DIRECTION) : "", i ? F20 : &aether_display_64, i ? C_DIM : C_TEXT);
        lv_obj_t *b = text(r, i ? S(S_HEIGHT) : "", i ? F20 : &aether_display_64, i ? C_DIM : C_TEXT);
        if (!i) {
            s_w.dir = a;
            s_w.alt = b;
        }
    }
}

/* Every second while it passes. */
static void live_show(void)
{
    char s[48];
    char v[24];
    const double now = now_utc();
    const sky_look_t l = look_at(now);
    const sky_pass_t *p = &s_open.row.p;
    float x;
    float y;
    if (s_w.halo && spot_at(now, &x, &y)) {
        lv_obj_set_pos(s_w.halo, (int)x - 20, (int)y - 20);
    }
    if (s_w.dir) {
        set_text(s_w.dir, fmt_dir16(l.az, s, sizeof s));
        snprintf(s, sizeof s, "%d°", (int)(l.alt + 0.5f));
        set_text(s_w.alt, s);
        const double top = p->best - now;
        set_text(s_w.fact[0], top > 0 ? fmt_in(top, s, sizeof s) : fmt_at(p->best_alt, p->best_az, s, sizeof s));
        set_text(s_w.fact[1], fmt_in(p->to - now, s, sizeof s));
        snprintf(s, sizeof s, "%d", (int)(l.km + 0.5f));
        set_text(s_w.fact[2], s);
    } else if (s_w.fact[0]) {
        snprintf(s, sizeof s, "%d°", (int)(l.alt + 0.5f));
        set_text(s_w.fact[0], s);
        set_text(s_w.fact[1], fmt_dir16(l.az, s, sizeof s));
    }
    const sky_radio_t *radio = sky_radio_of(s_open.sat.norad);
    if (s_w.down && radio) {
        const uint32_t f = middle(radio->line[0].down, radio->line[0].down_to);
        set_text(s_w.down, fmt_mhz((double)f * 1000 + doppler(f, now), 4, v, sizeof v));
    }
    if (s_w.up && radio) { /* the other way round, so it arrives where it listens */
        const uint32_t f = middle(radio->line[0].up, radio->line[0].up_to);
        set_text(s_w.up, fmt_mhz((double)f * 1000 - doppler(f, now), 4, v, sizeof v));
    }
}

static void eye_side(lv_obj_t *b)
{
    char s[24];
    const sky_pass_t *p = &s_open.row.p;
    if (s_open.live) {
        look_card(b);
        lv_obj_t *f = row(b, 12);
        s_w.fact[0] = fact_at(f, S_MAXIMUM, p->best, "", false);
        s_w.fact[1] = fact_at(f, S_LEAVES, p->to, "", false);
        lv_obj_t *c = fact(f, S(S_DISTANCE), "", "km", false);
        s_w.fact[2] = lv_obj_get_child(c, 1);
        return;
    }
    lv_obj_t *f = row(b, 12);
    fact_at(f, S_APPEARS, p->from, fmt_at(p->from_alt, p->from_az, s, sizeof s), false);
    fact_at(f, S_MAXIMUM, p->best, fmt_at(p->best_alt, p->best_az, s, sizeof s), true);
    fact_at(f, S_LEAVES, p->to, fmt_at(p->to_alt, p->to_az, s, sizeof s), false);
    pass_times(b);
}

static void radio_side(lv_obj_t *b)
{
    char s[24];
    const sky_pass_t *p = &s_open.row.p;
    const sky_radio_t *radio = sky_radio_of(s_open.sat.norad);
    lv_obj_t *f = row(b, 12);
    if (s_open.live) {
        lv_obj_t *c = fact(f, S(S_NOW_LONG), "0", " ", true);
        s_w.fact[0] = lv_obj_get_child(c, 1);
        s_w.fact[1] = lv_obj_get_child(lv_obj_get_child(c, 2), 0);
    } else {
        fact_at(f, S_RISES, p->rise, fmt_dir16(p->az_rise, s, sizeof s), false);
    }
    fact_at(f, S_MAXIMUM, p->top, fmt_at(p->alt, p->az, s, sizeof s), !s_open.live);
    fact_at(f, S_SETS, p->set, fmt_dir16(p->az_set, s, sizeof s), false);
    if (!radio) {
        pass_times(b);
        return;
    }
    if (s_open.live) {
        tune(b, radio);
        return;
    }
    frequencies(b, radio);
    doppler_card(b, middle(radio->line[0].down, radio->line[0].down_to));
}

void sats_pass(lv_obj_t *page)
{
    char s[64];
    char d[32];
    const double begins = row_begins(&s_open.row, s_open.eye);
    s_open.live = passing();
    name_of(&s_open.sat, s, sizeof s);
    lv_obj_t *h = heading(page, s, s_open.live ? S(S_PASSING) : fmt_weekday(begins, d, sizeof d));
    if (s_open.from == V_TABS) {
        chip(h, NULL, S(S_MORE_PASSES), F20, false, A_SAT, DO(DO_ONE, 0));
    }
    lv_obj_t *left;
    lv_obj_t *right;
    two_columns(page, &left, &right);
    if (!s_wide) {
        left = right; /* all of it scrolls */
    }
    int z = s_cw > 440 ? 440 : s_cw;
    if (s_wide) {
        z = s_ch - 64 - 106 - (s_open.eye && !s_open.live ? 38 : 0);
    } else if (!s_open.eye) {
        z = 360;
    }
    pass_map(left, z);
    if (s_open.eye && !s_open.live) {
        eye_legend(left);
    }
    if (s_open.eye) {
        eye_side(right);
    } else {
        radio_side(right);
    }
    if (s_open.live) {
        live_show();
    }
    orb_bar(under(page, left), s_open.sat.epoch, fabs(s_open.row.p.top - s_open.sat.epoch) / SKY_DAY);
}

/* ------------------------------------------------------------ one satellite */

static int one_index(void)
{
    for (int i = 0; i < s_orb[s_one.group].n; i++) {
        if (s_orb[s_one.group].sat[i].norad == s_one.sat.norad) {
            return i;
        }
    }
    return -1;
}

static void one_list(lv_obj_t *right)
{
    char s[96];
    char d[32];
    const int i = one_index();
    const bool eye = s_one.mode == ONE_EYE;
    if (i >= 0) {
        list_make(&s_own, s_one.group, i, eye);
    }
    if (!s_own.done && i >= 0) {
        wrap_text(right, S(S_COMPUTING), F26, C_DIM);
        return;
    }
    lv_obj_t *c = NULL;
    float best = 0;
    for (int k = 0; k < s_own.n; k++) {
        const float alt = eye ? s_own.row[k].p.best_alt : s_own.row[k].p.alt;
        best = alt > best ? alt : best;
    }
    int shown = 0;
    for (int k = 0; i >= 0 && k < s_own.n && shown < ROWS_SHOWN; k++) {
        const row_t *r = &s_own.row[k];
        if (s_follow && row_ends(r, eye) <= now_utc()) {
            continue;
        }
        const float alt = eye ? r->p.best_alt : r->p.alt;
        c = c ? c : card(right, C_CARD, 20, 0, 0);
        row_sub(r, eye, NULL, s, sizeof s);
        pass_row(c, k, fmt_weekday(row_begins(r, eye), d, sizeof d), s, alt, eye ? r->p.best_az : r->p.az, alt >= best);
        shown++;
    }
    if (!shown) {
        snprintf(s, sizeof s, S(S_NONE_SOON), DAYS_ONE);
        wrap_text(right, s, F26, C_DIM);
    }
}

void sats_one(lv_obj_t *page)
{
    char s[160];
    char v[96];
    const sky_radio_t *radio = sky_radio_of(s_one.sat.norad);
    name_of(&s_one.sat, s, sizeof s);
    snprintf(v, sizeof v, "%d", (int)s_one.sat.norad);
    heading(page, s, v);
    lv_obj_t *left;
    lv_obj_t *right;
    two_columns(page, &left, &right);
    lv_obj_t *c = card(left, C_COOL, 20, 16, 0);
    lv_obj_t *r = row(c, 16);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    sat_icon(r, 44, C_COOL);
    lv_obj_t *k = grow_col(r, 4);
    int what = strstr(s_one.sat.name, " R/B") ? S_ROCKET_STAGE : S_SATELLITE;
    what = s_one.sat.norad == ISS ? S_ISS : what;
    what = s_one.sat.norad == TIANGONG ? S_TIANGONG : what;
    what = s_one.sat.norad == HUBBLE ? S_HUBBLE : what;
    wrap_text(k, S(what), F26, C_TEXT);
    const int minutes = (int)(6.283185307 / s_one.sat.n + 0.5);
    const int km = (int)((s_one.sat.a - 1) * 637.8135f + 0.5f) * 10;
    const bool crew = s_one.sat.norad == ISS || s_one.sat.norad == TIANGONG;
    snprintf(s, sizeof s, "%s", crew ? S(S_CREWED) : "");
    snprintf(v, sizeof v, S(S_ORBIT_INFO), minutes, km);
    snprintf(s + strlen(s), sizeof s - strlen(s), "%s%s", crew ? " " : "", v);
    wrap_text(k, s, F20, C_DIM);
    r = row(left, 10);
    const bool bright = s_one.group == G_VISIBLE;
    static const int MODE[3] = {S_VISIBLE, S_ALL_PASSES, S_RADIO};
    for (int i = bright ? ONE_EYE : ONE_ALL; i <= (radio ? ONE_RADIO : ONE_ALL); i++) {
        lv_obj_t *b = chip(r, NULL, S(MODE[i]), F20, i == (int)s_one.mode, A_SAT, DO(DO_MODE, i));
        lv_obj_set_flex_grow(b, 1);
        lv_obj_set_style_pad_hor(b, 10, LV_PART_MAIN);
    }
    if (s_one.mode == ONE_RADIO && radio) {
        frequencies(right, radio);
    } else {
        one_list(right);
    }
    orb_bar(under(page, left), s_one.sat.epoch, 0);
}

/* ----------------------------------------------------------- the settings */

void sats_settings(lv_obj_t *parent)
{
    char s[64];
    lv_obj_t *c = card(parent, C_CARD, 20, 16, 10);
    text(c, S(S_ORBITS_TITLE), F26, C_TEXT);
    lv_obj_t *r = row(c, 16);
    lv_obj_t *k = grow_col(r, 2);
    wrap_text(k, S(S_AUTO), F26, C_TEXT);
    wrap_text(k, S(S_AUTO_SUB), F20, C_DIM);
    toggle(r, !s_opt.no_auto, A_SAT, DO(DO_AUTO, 0));
    rule_above(c);
    for (int g = 0; g <= GROUPS; g++) {
        r = row(c, 12);
        lv_obj_set_height(r, 36);
        fit_text(r, S(g < GROUPS ? GROUP_LONG[g] : S_FREQS), F20, C_DIM);
        if (g < GROUPS && s_orb[g].n) {
            char d[24];
            char t[16];
            snprintf(s, sizeof s, "%s, %s", fmt_short(s_orb[g].epoch, d, sizeof d), fmt_clock(s_orb[g].epoch, t, sizeof t));
        } else {
            snprintf(s, sizeof s, "%s", S(g < GROUPS ? S_NEVER : S_FREQS_IN));
        }
        text(r, s, F20, C_TEXT);
    }
    wrap_text(c, S(S_CREDIT), F20, C_DIM);
}

/* ------------------------------------------------------------ what is done */

static void open_row(int i)
{
    const bool own = s_view == V_SAT;
    const list_t *l = own ? &s_own : &s_list;
    if (!l->done || i >= l->n) {
        return;
    }
    const int group = own ? s_one.group : s_opt.group;
    if (l->key.loaded != s_loaded || l->row[i].sat >= s_orb[group].n) {
        return; /* made with other orbits: it is about to be made again */
    }
    s_open.row = l->row[i];
    s_open.sat = s_orb[group].sat[s_open.row.sat];
    s_open.group = group;
    s_open.eye = own ? s_one.mode == ONE_EYE : group == G_VISIBLE;
    s_open.from = own ? V_SAT : V_TABS;
    s_view = V_PASS;
}

void sats_act(int v)
{
    const int i = v & 1023;
    switch ((do_t)(v >> 10)) {
    case DO_GROUP:
        s_opt.group = (uint8_t)i;
        settings_save();
        break;
    case DO_FILTER: s_view = V_SAT_SHOW; break;
    case DO_ALL:
        s_opt.all = i;
        settings_save();
        break;
    case DO_SEE_ALL:
        s_opt.all = true;
        settings_save();
        break;
    case DO_MIN:
        s_opt.min = (uint8_t)i;
        settings_save();
        break;
    case DO_ROW: open_row(i); break;
    case DO_DOWNLOAD: download(); break;
    case DO_CANCEL: download_stop(); break;
    case DO_ONE:
        s_one.sat = s_open.sat;
        s_one.group = s_open.group;
        s_one.mode = s_open.eye ? ONE_EYE : ONE_ALL;
        s_view = V_SAT;
        break;
    case DO_MODE: s_one.mode = i; break;
    case DO_AUTO:
        s_opt.no_auto = !s_opt.no_auto;
        settings_save();
        return;
    case DO_NONE: return;
    }
    request_render();
}

bool sats_back(void)
{
    if (s_view != V_PASS) {
        return false;
    }
    s_view = s_open.from;
    return true;
}

/* ---------------------------------------------------------------- lifecycle */

void sats_open(void)
{
    s_loading = -1;
    s_offline = s_asked = s_quiet = s_latest = false;
    memset(&s_w, 0, sizeof s_w);
    orbits_load();
}

void sats_close(void)
{
    download_stop();
    job_stop();
    for (int g = 0; g < GROUPS; g++) {
        heap_caps_free(s_orb[g].sat);
    }
    memset(s_orb, 0, sizeof s_orb);
    heap_caps_free(s_list.row);
    heap_caps_free(s_own.row);
    memset(&s_list, 0, sizeof s_list);
    memset(&s_own, 0, sizeof s_own);
    memset(&s_w, 0, sizeof s_w);
}

void sats_forget_widgets(void) { memset(&s_w, 0, sizeof s_w); }

void sats_tick(void)
{
    static bool waiting;
    char v[48];
    download_tick();
    if (!os_time_is_set()) {
        return;
    }
    const bool wait = must_wait() > 0;
    if (waiting && !wait && on_screen()) { /* it can be asked again */
        request_render();
    }
    waiting = wait;
    if (s_view == V_PASS) {
        if (s_open.live != passing()) {
            request_render();
        } else if (s_open.live) {
            live_show();
        }
    } else if (s_view == V_TABS && s_tab == TAB_SATS && s_w.in) {
        const bool eye = s_opt.group == G_VISIBLE;
        const int next = next_row(&s_list, eye);
        if (next < 0 || fabs(row_begins(&s_list.row[next], eye) - s_w.next) > 0.5) {
            request_render(); /* that one has passed */
        } else {
            set_text(s_w.in, fmt_in(s_w.next - now_utc(), v, sizeof v));
        }
    }
}
