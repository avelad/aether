#include "os_time.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <sys/time.h>

#include "board.h"
#include "esp_log.h"

static const char *TAG = "os_time";
#include "nvs.h"
#include "os_i18n.h"

/* Curated timezones with proper POSIX rules (DST where it applies). */
static const struct {
    const char *label;
    const char *posix;
} ZONES[] = {
    {"UTC", "UTC0"},
    {"London", "GMT0BST,M3.5.0/1,M10.5.0"},
    {"Lisbon", "WET0WEST,M3.5.0/1,M10.5.0"},
    {"Madrid", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"Paris", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"Berlin", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"Rome", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"Athens", "EET-2EEST,M3.5.0/3,M10.5.0/4"},
    {"Moscow", "MSK-3"},
    {"Dubai", "<+04>-4"},
    {"India", "IST-5:30"},
    {"Shanghai", "CST-8"},
    {"Tokyo", "JST-9"},
    {"Sydney", "AEST-10AEDT,M10.1.0,M4.1.0/3"},
    {"New York", "EST5EDT,M3.2.0,M11.1.0"},
    {"Chicago", "CST6CDT,M3.2.0,M11.1.0"},
    {"Denver", "MST7MDT,M3.2.0,M11.1.0"},
    {"Los Angeles", "PST8PDT,M3.2.0,M11.1.0"},
    {"São Paulo", "<-03>3"},
    {"Mexico City", "CST6"},
};
#define ZONE_COUNT ((int)(sizeof(ZONES) / sizeof(ZONES[0])))

/* Localized month abbreviations for OS_DATE_TEXT. */
static const char *const MONTHS[OS_LANG_COUNT][12] = {
    [OS_LANG_EN] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                    "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"},
    [OS_LANG_ES] = {"ene", "feb", "mar", "abr", "may", "jun",
                    "jul", "ago", "sep", "oct", "nov", "dic"},
    [OS_LANG_FR] = {"janv", "févr", "mars", "avr", "mai", "juin",
                    "juil", "août", "sept", "oct", "nov", "déc"},
    [OS_LANG_DE] = {"Jan", "Feb", "Mär", "Apr", "Mai", "Jun",
                    "Jul", "Aug", "Sep", "Okt", "Nov", "Dez"},
    [OS_LANG_IT] = {"gen", "feb", "mar", "apr", "mag", "giu",
                    "lug", "ago", "set", "ott", "nov", "dic"},
    [OS_LANG_PT] = {"jan", "fev", "mar", "abr", "mai", "jun",
                    "jul", "ago", "set", "out", "nov", "dez"},
};

/* Full month names, for the Calendar's headers. */
static const char *const MONTHS_FULL[OS_LANG_COUNT][12] = {
    [OS_LANG_EN] = {"January", "February", "March", "April", "May", "June",
                    "July", "August", "September", "October", "November", "December"},
    [OS_LANG_ES] = {"enero", "febrero", "marzo", "abril", "mayo", "junio",
                    "julio", "agosto", "septiembre", "octubre", "noviembre", "diciembre"},
    [OS_LANG_FR] = {"janvier", "février", "mars", "avril", "mai", "juin",
                    "juillet", "août", "septembre", "octobre", "novembre", "décembre"},
    [OS_LANG_DE] = {"Januar", "Februar", "März", "April", "Mai", "Juni",
                    "Juli", "August", "September", "Oktober", "November", "Dezember"},
    [OS_LANG_IT] = {"gennaio", "febbraio", "marzo", "aprile", "maggio", "giugno",
                    "luglio", "agosto", "settembre", "ottobre", "novembre", "dicembre"},
    [OS_LANG_PT] = {"janeiro", "fevereiro", "março", "abril", "maio", "junho",
                    "julho", "agosto", "setembro", "outubro", "novembro", "dezembro"},
};

/* Weekday names, 0 = Monday. */
static const char *const DAYS_FULL[OS_LANG_COUNT][7] = {
    [OS_LANG_EN] = {"Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"},
    [OS_LANG_ES] = {"lunes", "martes", "miércoles", "jueves", "viernes", "sábado", "domingo"},
    [OS_LANG_FR] = {"lundi", "mardi", "mercredi", "jeudi", "vendredi", "samedi", "dimanche"},
    [OS_LANG_DE] = {"Montag", "Dienstag", "Mittwoch", "Donnerstag", "Freitag", "Samstag", "Sonntag"},
    [OS_LANG_IT] = {"lunedì", "martedì", "mercoledì", "giovedì", "venerdì", "sabato", "domenica"},
    [OS_LANG_PT] = {"segunda-feira", "terça-feira", "quarta-feira", "quinta-feira",
                    "sexta-feira", "sábado", "domingo"},
};

/* Grid-header form. Two letters where one would be ambiguous — English M/T/W/T
 * and German M/D/M/D are unreadable single-lettered. Spanish keeps its
 * conventional X for miércoles. */
static const char *const DAYS_SHORT[OS_LANG_COUNT][7] = {
    [OS_LANG_EN] = {"Mo", "Tu", "We", "Th", "Fr", "Sa", "Su"},
    [OS_LANG_ES] = {"L", "M", "X", "J", "V", "S", "D"},
    [OS_LANG_FR] = {"lu", "ma", "me", "je", "ve", "sa", "di"},
    [OS_LANG_DE] = {"Mo", "Di", "Mi", "Do", "Fr", "Sa", "So"},
    [OS_LANG_IT] = {"lu", "ma", "me", "gi", "ve", "sa", "do"},
    [OS_LANG_PT] = {"seg", "ter", "qua", "qui", "sex", "sáb", "dom"},
};

static bool          s_h24 = true;
static os_date_fmt_t s_datefmt = OS_DATE_DMY;
/* -1 = follow the language; 0 = Monday; 6 = Sunday. */
static int s_week_start = -1;
static char          s_tz[48] = "UTC0";
static char          s_tzlabel[24] = "UTC";
static bool          s_clock_set;

/* --- persistence --- */

static void save(void)
{
    nvs_handle_t h;
    if (nvs_open("time", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "h24", s_h24 ? 1 : 0);
        nvs_set_i32(h, "datefmt", (int32_t)s_datefmt);
        nvs_set_i32(h, "wkstart", (int32_t)s_week_start);
        nvs_set_str(h, "tz", s_tz);
        nvs_set_str(h, "tzlabel", s_tzlabel);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void apply_tz(void)
{
    setenv("TZ", s_tz, 1);
    tzset();
}

void os_time_init(void)
{
    nvs_handle_t h;
    if (nvs_open("time", NVS_READONLY, &h) == ESP_OK) {
        int32_t v;
        if (nvs_get_i32(h, "h24", &v) == ESP_OK) s_h24 = v != 0;
        if (nvs_get_i32(h, "datefmt", &v) == ESP_OK && v >= 0 && v < OS_DATE_COUNT)
            s_datefmt = (os_date_fmt_t)v;
        if (nvs_get_i32(h, "wkstart", &v) == ESP_OK && (v == -1 || v == 0 || v == 6))
            s_week_start = v;
        size_t n = sizeof(s_tz);
        nvs_get_str(h, "tz", s_tz, &n);
        n = sizeof(s_tzlabel);
        nvs_get_str(h, "tzlabel", s_tzlabel, &n);
        nvs_close(h);
    }
    apply_tz();

    /* The RTC read moved out of here — see os_time_restore_from_rtc(). */
}

/* THE RTC CANNOT BE READ BEFORE THE BOARD EXISTS, and this ran in os_time_init()
 * which app_main calls BEFORE board_init(). board_rtc_read() asks the driver for
 * a PCF8563 that has not been created yet, so it failed on every boot: the clock
 * was never restored, os_time_is_set() was always false, and the device behaved
 * as though it had no RTC at all.
 *
 * The prefs and the timezone still have to be applied early -- everything that
 * formats a time needs them -- so the split is deliberate rather than a move. */
void os_time_restore_from_rtc(void)
{
    /* The RTC keeps time across power cycles, so it is the cheap primary
     * source — no radio, no satellites, no waiting. */
    board_rtc_time_t r;
    if (board_rtc_read(&r)) {
        /* The RTC holds UTC; timegm is absent in newlib, and TZ is already
         * applied above, so mktime would double-correct. Convert by hand. */
        static const int cum[12] = {0,31,59,90,120,151,181,212,243,273,304,334};
        int y = r.year, m = r.month;
        long days = (y - 1970) * 365L + ((y - 1969) / 4) - ((y - 1901) / 100) +
                    ((y - 1601) / 400) + cum[m - 1] + (r.day - 1);
        bool leap = (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
        if (leap && m > 2) days += 1;
        struct timeval tv = {
            .tv_sec = (time_t)(days * 86400L + r.hour * 3600 + r.minute * 60 + r.second),
            .tv_usec = 0,
        };
        settimeofday(&tv, NULL);
        s_clock_set = true;
        ESP_LOGI(TAG, "clock restored from RTC: %04d-%02d-%02d %02d:%02d:%02d UTC",
                 r.year, r.month, r.day, r.hour, r.minute, r.second);
    } else {
        /* Said out loud, because "the clock is wrong" and "the clock was never
         * set" look identical from the outside and need different answers. */
        ESP_LOGW(TAG, "no time from the RTC — waiting for GNSS or the network");
    }
}

void os_time_set_utc(int64_t epoch)
{
    if (epoch <= 0) return;
    struct timeval tv = { .tv_sec = (time_t)epoch, .tv_usec = 0 };
    settimeofday(&tv, NULL);
    s_clock_set = true;

    /* Persist so the next boot needs no time source at all. */
    time_t t = (time_t)epoch;
    struct tm g;
    gmtime_r(&t, &g);
    board_rtc_time_t r = {
        .year = g.tm_year + 1900, .month = g.tm_mon + 1, .day = g.tm_mday,
        .hour = g.tm_hour, .minute = g.tm_min, .second = g.tm_sec,
    };
    board_rtc_write(&r);
}

bool os_time_is_set(void) { return s_clock_set; }

/* --- prefs --- */

bool os_time_is_24h(void) { return s_h24; }
void os_time_set_24h(bool on) { s_h24 = on; save(); }
os_date_fmt_t os_time_date_fmt(void) { return s_datefmt; }
void os_time_set_date_fmt(os_date_fmt_t f)
{
    if (f >= 0 && f < OS_DATE_COUNT) { s_datefmt = f; save(); }
}

const char *os_time_tz_label(void) { return s_tzlabel; }

int os_time_zone_count(void) { return ZONE_COUNT; }
const char *os_time_zone_label(int i)
{
    return (i >= 0 && i < ZONE_COUNT) ? ZONES[i].label : "";
}
const char *os_time_zone_posix(int i)
{
    return (i >= 0 && i < ZONE_COUNT) ? ZONES[i].posix : "UTC0";
}

void os_time_set_zone(const char *posix, const char *label)
{
    if (posix) strlcpy(s_tz, posix, sizeof(s_tz));
    if (label) strlcpy(s_tzlabel, label, sizeof(s_tzlabel));
    apply_tz();
    save();
}

/* --- localized calendar names --- */

const char *os_time_month_name(int m)
{
    if (m < 1 || m > 12) return "";
    const char *s = MONTHS_FULL[os_i18n_lang()][m - 1];
    return s ? s : MONTHS_FULL[OS_LANG_EN][m - 1];
}

const char *os_time_month_abbr(int m)
{
    if (m < 1 || m > 12) return "";
    const char *s = MONTHS[os_i18n_lang()][m - 1];
    return s ? s : MONTHS[OS_LANG_EN][m - 1];
}

const char *os_time_weekday_name(int w)
{
    if (w < 0 || w > 6) return "";
    const char *s = DAYS_FULL[os_i18n_lang()][w];
    return s ? s : DAYS_FULL[OS_LANG_EN][w];
}

const char *os_time_weekday_short(int w)
{
    if (w < 0 || w > 6) return "";
    const char *s = DAYS_SHORT[os_i18n_lang()][w];
    return s ? s : DAYS_SHORT[OS_LANG_EN][w];
}

int os_time_week_start(void)
{
    /* A REGION rule, not a language one, which is why it is a setting and not a
     * table keyed on os_i18n_lang(). The same language splits both ways: en-GB
     * starts Monday and en-US Sunday, pt-PT Monday and pt-BR Sunday, es-ES
     * Monday and es-MX Sunday. No language we ship can decide this on its own.
     *
     * Automatic keeps the old behaviour — every language we ship is written in
     * its Monday-first form — and anyone the default is wrong for can say so. */
    if (s_week_start == 0 || s_week_start == 6) return s_week_start;
    return 0;
}

int  os_time_week_start_pref(void) { return s_week_start; }
void os_time_set_week_start(int pref)
{
    if (pref != -1 && pref != 0 && pref != 6) return;
    s_week_start = pref;
    save();
}

/* --- formatting --- */

static void fmt_clock_tm(const struct tm *tm, char *buf, size_t n)
{
    if (s_h24) {
        strftime(buf, n, "%H:%M", tm);
    } else {
        int h = tm->tm_hour % 12;
        if (h == 0) h = 12;
        snprintf(buf, n, "%d:%02d %s", h, tm->tm_min, tm->tm_hour < 12 ? "AM" : "PM");
    }
}

static void fmt_date_tm(const struct tm *tm, char *buf, size_t n)
{
    switch (s_datefmt) {
        case OS_DATE_MDY: strftime(buf, n, "%m/%d/%Y", tm); break;
        case OS_DATE_YMD: strftime(buf, n, "%Y-%m-%d", tm); break;
        case OS_DATE_TEXT:
            snprintf(buf, n, "%d %s %d", tm->tm_mday,
                     MONTHS[os_i18n_lang()][tm->tm_mon], tm->tm_year + 1900);
            break;
        case OS_DATE_DMY:
        default: strftime(buf, n, "%d/%m/%Y", tm); break;
    }
}

void os_time_clock(char *buf, size_t n)
{
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    fmt_clock_tm(&tm, buf, n);
}

void os_time_date(char *buf, size_t n)
{
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    fmt_date_tm(&tm, buf, n);
}

void os_time_stamp(long long epoch, char *buf, size_t n)
{
    time_t t = (time_t)epoch;
    struct tm tm;
    localtime_r(&t, &tm);
    char d[24], c[16];
    fmt_date_tm(&tm, d, sizeof(d));
    fmt_clock_tm(&tm, c, sizeof(c));
    snprintf(buf, n, "%s %s", d, c);
}
