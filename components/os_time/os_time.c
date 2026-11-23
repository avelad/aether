#include "os_time.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <stdatomic.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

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
    [OS_LANG_EN] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"},
    [OS_LANG_ES] = {"ene", "feb", "mar", "abr", "may", "jun", "jul", "ago", "sep", "oct", "nov", "dic"},
    [OS_LANG_FR] = {"janv", "févr", "mars", "avr", "mai", "juin", "juil", "août", "sept", "oct", "nov",
        "déc"},
    [OS_LANG_DE] = {"Jan", "Feb", "Mär", "Apr", "Mai", "Jun", "Jul", "Aug", "Sep", "Okt", "Nov", "Dez"},
    [OS_LANG_IT] = {"gen", "feb", "mar", "apr", "mag", "giu", "lug", "ago", "set", "ott", "nov", "dic"},
    [OS_LANG_PT] = {"jan", "fev", "mar", "abr", "mai", "jun", "jul", "ago", "set", "out", "nov", "dez"},
};

/* Full month names, for the Calendar's headers. */
static const char *const MONTHS_FULL[OS_LANG_COUNT][12] = {
    [OS_LANG_EN] = {"January", "February", "March", "April", "May", "June", "July", "August", "September",
        "October", "November", "December"},
    [OS_LANG_ES] = {"enero", "febrero", "marzo", "abril", "mayo", "junio", "julio", "agosto", "septiembre",
        "octubre", "noviembre", "diciembre"},
    [OS_LANG_FR] = {"janvier", "février", "mars", "avril", "mai", "juin", "juillet", "août", "septembre",
        "octobre", "novembre", "décembre"},
    [OS_LANG_DE] = {"Januar", "Februar", "März", "April", "Mai", "Juni", "Juli", "August", "September",
        "Oktober", "November", "Dezember"},
    [OS_LANG_IT] = {"gennaio", "febbraio", "marzo", "aprile", "maggio", "giugno", "luglio", "agosto",
        "settembre", "ottobre", "novembre", "dicembre"},
    [OS_LANG_PT] = {"janeiro", "fevereiro", "março", "abril", "maio", "junho", "julho", "agosto", "setembro",
        "outubro", "novembro", "dezembro"},
};

/* Weekday names, 0 = Monday. */
static const char *const DAYS_FULL[OS_LANG_COUNT][7] = {
    [OS_LANG_EN] = {"Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"},
    [OS_LANG_ES] = {"lunes", "martes", "miércoles", "jueves", "viernes", "sábado", "domingo"},
    [OS_LANG_FR] = {"lundi", "mardi", "mercredi", "jeudi", "vendredi", "samedi", "dimanche"},
    [OS_LANG_DE] = {"Montag", "Dienstag", "Mittwoch", "Donnerstag", "Freitag", "Samstag", "Sonntag"},
    [OS_LANG_IT] = {"lunedì", "martedì", "mercoledì", "giovedì", "venerdì", "sabato", "domenica"},
    [OS_LANG_PT] = {"segunda-feira", "terça-feira", "quarta-feira", "quinta-feira", "sexta-feira", "sábado",
        "domingo"},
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

static bool s_h24 = true;
static os_date_fmt_t s_datefmt = OS_DATE_DMY;
/* -1 = follow the language; 0 = Monday; 6 = Sunday. */
static int s_week_start = -1;
static char s_tz[48] = "UTC0";
static char s_tzlabel[24] = "UTC";
static atomic_int s_clock_source;
static SemaphoreHandle_t s_clock_mutex;
static bool s_rtc_mesh;
#ifdef AETHER_SIM
static atomic_llong s_clock_offset;
#endif

int64_t os_time_now(void)
{
    const int64_t now = (int64_t)time(NULL);
#ifdef AETHER_SIM
    return now + atomic_load(&s_clock_offset);
#else
    return now;
#endif
}

static bool clock_apply(int64_t epoch)
{
#ifdef AETHER_SIM
    atomic_store(&s_clock_offset, epoch - (int64_t)time(NULL));
    return true;
#else
    const struct timeval tv = {.tv_sec = (time_t)epoch, .tv_usec = 0};
    return settimeofday(&tv, NULL) == 0;
#endif
}

/* Keep a mesh-seeded internal RTC from becoming an authoritative source after
 * a warm reboot. Only authoritative time is copied into an independent RTC. */
static bool clock_origin_save(bool mesh)
{
    nvs_handle_t h;
    if (nvs_open("time", NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    bool ok = nvs_set_i32(h, "rtc_mesh", mesh ? 1 : 0) == ESP_OK;
    if (ok) {
        ok = nvs_commit(h) == ESP_OK;
    }
    nvs_close(h);
    if (ok) {
        s_rtc_mesh = mesh;
    }
    return ok;
}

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
    if (!s_clock_mutex) {
        s_clock_mutex = xSemaphoreCreateMutex();
    }
    nvs_handle_t h;
    if (nvs_open("time", NVS_READONLY, &h) == ESP_OK) {
        int32_t v;
        int32_t mesh = 0;
        if (nvs_get_i32(h, "rtc_mesh", &mesh) == ESP_OK) {
            s_rtc_mesh = mesh != 0;
        }
        if (nvs_get_i32(h, "h24", &v) == ESP_OK) {
            s_h24 = v != 0;
        }
        if (nvs_get_i32(h, "datefmt", &v) == ESP_OK && v >= 0 && v < OS_DATE_COUNT) {
            s_datefmt = (os_date_fmt_t)v;
        }
        if (nvs_get_i32(h, "wkstart", &v) == ESP_OK && (v == -1 || v == 0 || v == 6)) {
            s_week_start = v;
        }
        size_t n = sizeof(s_tz);
        nvs_get_str(h, "tz", s_tz, &n);
        n = sizeof(s_tzlabel);
        nvs_get_str(h, "tzlabel", s_tzlabel, &n);
        nvs_close(h);
    }
    apply_tz();

    /* The RTC read moved out of here — see os_time_restore_from_rtc(). */
}

/* Board RTC and retained internal RTC are local sources. Read this after the
 * board exists and before the radio supervisor can propose fallback time. */
void os_time_restore_from_rtc(void)
{
    if (!s_clock_mutex || xSemaphoreTake(s_clock_mutex, portMAX_DELAY) != pdTRUE) {
        return;
    }
    if (os_time_source() > OS_TIME_MESH) {
        xSemaphoreGive(s_clock_mutex);
        return;
    }
    board_rtc_time_t r;
    if (board_rtc_read(&r) && r.year >= 2024 && r.year < 2100 && r.month >= 1 && r.month <= 12 &&
        r.day >= 1 && r.day <= 31 && r.hour >= 0 && r.hour <= 23 && r.minute >= 0 && r.minute <= 59 &&
        r.second >= 0 && r.second <= 59) {
        static const int cum[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
        const int y = r.year;
        const int m = r.month;
        int64_t days = (y - 1970) * 365LL + ((y - 1969) / 4) - ((y - 1901) / 100) + ((y - 1601) / 400) +
                       cum[m - 1] + (r.day - 1);
        if (m > 2 && (y % 4 == 0 && (y % 100 != 0 || y % 400 == 0))) {
            days++;
        }
        if (clock_apply(days * 86400 + (int64_t)r.hour * 3600 + (int64_t)r.minute * 60 + r.second)) {
            atomic_store(&s_clock_source, OS_TIME_RTC);
            if (s_rtc_mesh) {
                clock_origin_save(false);
            }
            ESP_LOGI(TAG, "clock restored from board RTC: %04d-%02d-%02d %02d:%02d:%02d UTC", r.year, r.month,
                r.day, r.hour, r.minute, r.second);
        }
    }
    if (os_time_source() == OS_TIME_NONE) {
        const int64_t retained = os_time_now();
        if (retained >= 1704067200 && retained < 4102444800LL) {
            atomic_store(&s_clock_source, s_rtc_mesh ? OS_TIME_MESH : OS_TIME_RTC);
            ESP_LOGI(TAG, "clock retained by internal RTC (%s origin)", s_rtc_mesh ? "mesh" : "local");
        } else {
            ESP_LOGW(TAG, "no valid RTC time; awaiting GNSS, Internet or mesh");
        }
    }
    xSemaphoreGive(s_clock_mutex);
}

void os_time_set_utc(int64_t epoch)
{
    if (epoch < 1704067200 || epoch >= 4102444800LL || !s_clock_mutex ||
        xSemaphoreTake(s_clock_mutex, portMAX_DELAY) != pdTRUE) {
        return;
    }
    if (!clock_apply(epoch)) {
        xSemaphoreGive(s_clock_mutex);
        return;
    }
    atomic_store(&s_clock_source, OS_TIME_EXTERNAL);
    clock_origin_save(false);

    /* Persist so the next boot needs no time source at all. */
    time_t t = (time_t)epoch;
    struct tm g;
    gmtime_r(&t, &g);
    board_rtc_time_t r = {
        .year = g.tm_year + 1900,
        .month = g.tm_mon + 1,
        .day = g.tm_mday,
        .hour = g.tm_hour,
        .minute = g.tm_min,
        .second = g.tm_sec,
    };
    board_rtc_write(&r);
    xSemaphoreGive(s_clock_mutex);
}

bool os_time_set_mesh_utc(uint32_t epoch)
{
    if (epoch < 1704067200u || epoch >= UINT32_C(4102444800) || !s_clock_mutex ||
        xSemaphoreTake(s_clock_mutex, portMAX_DELAY) != pdTRUE) {
        return false;
    }
    const bool ok = os_time_source() == OS_TIME_NONE && clock_origin_save(true) && clock_apply(epoch);
    if (ok) {
        atomic_store(&s_clock_source, OS_TIME_MESH);
    }
    xSemaphoreGive(s_clock_mutex);
    return ok;
}
os_time_source_t os_time_source(void)
{
    return (os_time_source_t)atomic_load(&s_clock_source);
}
bool os_time_is_set(void)
{
    return os_time_source() != OS_TIME_NONE;
}
bool os_time_is_trusted(void)
{
    return os_time_source() >= OS_TIME_RTC;
}
#ifdef AETHER_SIM
void os_time_test_reset(os_time_source_t source, int64_t epoch)
{
    xSemaphoreTake(s_clock_mutex, portMAX_DELAY);
    atomic_store(&s_clock_offset, epoch - (int64_t)time(NULL));
    atomic_store(&s_clock_source, source);
    xSemaphoreGive(s_clock_mutex);
}
#endif

/* --- prefs --- */

bool os_time_is_24h(void)
{
    return s_h24;
}
void os_time_set_24h(bool on)
{
    s_h24 = on;
    save();
}
os_date_fmt_t os_time_date_fmt(void)
{
    return s_datefmt;
}
void os_time_set_date_fmt(os_date_fmt_t f)
{
    if (f >= 0 && f < OS_DATE_COUNT) {
        s_datefmt = f;
        save();
    }
}

const char *os_time_tz_label(void)
{
    return s_tzlabel;
}

int os_time_zone_count(void)
{
    return ZONE_COUNT;
}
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
    if (posix) {
        strlcpy(s_tz, posix, sizeof(s_tz));
    }
    if (label) {
        strlcpy(s_tzlabel, label, sizeof(s_tzlabel));
    }
    apply_tz();
    save();
}

/* --- localized calendar names --- */

const char *os_time_month_name(int m)
{
    if (m < 1 || m > 12) {
        return "";
    }
    const char *s = MONTHS_FULL[os_i18n_lang()][m - 1];
    return s ? s : MONTHS_FULL[OS_LANG_EN][m - 1];
}

const char *os_time_month_abbr(int m)
{
    if (m < 1 || m > 12) {
        return "";
    }
    const char *s = MONTHS[os_i18n_lang()][m - 1];
    return s ? s : MONTHS[OS_LANG_EN][m - 1];
}

const char *os_time_weekday_name(int w)
{
    if (w < 0 || w > 6) {
        return "";
    }
    const char *s = DAYS_FULL[os_i18n_lang()][w];
    return s ? s : DAYS_FULL[OS_LANG_EN][w];
}

const char *os_time_weekday_short(int w)
{
    if (w < 0 || w > 6) {
        return "";
    }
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
     * Automatic means Monday — every language we ship is written in its
     * Monday-first form — and anyone the default is wrong for can say so. */
    if (s_week_start == 0 || s_week_start == 6) {
        return s_week_start;
    }
    return 0;
}

int os_time_week_start_pref(void)
{
    return s_week_start;
}
void os_time_set_week_start(int pref)
{
    if (pref != -1 && pref != 0 && pref != 6) {
        return;
    }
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
        if (h == 0) {
            h = 12;
        }
        snprintf(buf, n, "%d:%02d %s", h, tm->tm_min, tm->tm_hour < 12 ? "AM" : "PM");
    }
}

static void fmt_date_tm(const struct tm *tm, char *buf, size_t n)
{
    switch (s_datefmt) {
    case OS_DATE_MDY:
        strftime(buf, n, "%m/%d/%Y", tm);
        break;
    case OS_DATE_YMD:
        strftime(buf, n, "%Y-%m-%d", tm);
        break;
    case OS_DATE_TEXT:
        snprintf(buf, n, "%d %s %d", tm->tm_mday, MONTHS[os_i18n_lang()][tm->tm_mon], tm->tm_year + 1900);
        break;
    case OS_DATE_DMY:
    default:
        strftime(buf, n, "%d/%m/%Y", tm);
        break;
    }
}

void os_time_clock(char *buf, size_t n)
{
    time_t now = (time_t)os_time_now();
    struct tm tm;
    localtime_r(&now, &tm);
    fmt_clock_tm(&tm, buf, n);
}

void os_time_date(char *buf, size_t n)
{
    time_t now = (time_t)os_time_now();
    struct tm tm;
    localtime_r(&now, &tm);
    fmt_date_tm(&tm, buf, n);
}

void os_time_stamp(long long epoch, char *buf, size_t n)
{
    time_t t = (time_t)epoch;
    struct tm tm;
    localtime_r(&t, &tm);
    char d[24];
    char c[16];
    fmt_date_tm(&tm, d, sizeof(d));
    fmt_clock_tm(&tm, c, sizeof(c));
    snprintf(buf, n, "%s %s", d, c);
}
