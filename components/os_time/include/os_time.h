/*
 * os_time — system clock preferences (24h/12h, timezone, date format) and the
 * one place that formats the clock/date. Applies the POSIX TZ at boot so every
 * localtime_r() in the OS is already zone-correct. Changes take effect live.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    OS_DATE_DMY,   /* 21/07/2026 */
    OS_DATE_MDY,   /* 07/21/2026 */
    OS_DATE_YMD,   /* 2026-07-21 */
    OS_DATE_TEXT,  /* 21 Jul 2026 (localized month) */
    OS_DATE_COUNT,
} os_date_fmt_t;

/* Load preferences and clock-source provenance, apply the timezone and
 * initialize the clock mutex. Call early, after NVS and os_i18n. */
void os_time_init(void);

/* Restore from a valid board RTC, or the retained internal RTC when present.
 * Call after board_init(), before radio/background clock sources start. */
void os_time_restore_from_rtc(void);

/* Adopt an authoritative UTC time (SNTP or GNSS): sets the system clock and
 * writes it back to the RTC so it survives the next power cycle. */
void os_time_set_utc(int64_t epoch);

typedef enum {
    OS_TIME_NONE,
    OS_TIME_MESH,
    OS_TIME_RTC,
    OS_TIME_EXTERNAL, /* GNSS, Internet or an explicit local clock setting */
} os_time_source_t;

/* Mesh time is a one-time fallback, never written into the board RTC.
 * Source checks and clock writes are serialized against authoritative sync. */
bool os_time_set_mesh_utc(uint32_t epoch);
os_time_source_t os_time_source(void);
bool os_time_is_trusted(void); /* RTC or authoritative sync, excludes mesh */
int64_t os_time_now(void);

#ifdef AETHER_SIM
/* Isolated test clock: never changes the host's system clock. */
void os_time_test_reset(os_time_source_t source, int64_t epoch);
#endif

/* True when any usable wall-clock source exists, including mesh fallback.
 * Retention/security decisions use os_time_is_trusted() instead. */
bool os_time_is_set(void);

bool          os_time_is_24h(void);
void          os_time_set_24h(bool on);
os_date_fmt_t os_time_date_fmt(void);
void          os_time_set_date_fmt(os_date_fmt_t f);

/* Current timezone display label (e.g. "Madrid"). */
const char *os_time_tz_label(void);

/* Curated timezone list for the Settings picker. */
int         os_time_zone_count(void);
const char *os_time_zone_label(int i);
const char *os_time_zone_posix(int i);
/* Apply + persist a timezone (POSIX TZ string + a display label). Live. */
void        os_time_set_zone(const char *posix, const char *label);

/* --- localized calendar names ---------------------------------------------
 *
 * OS-level rather than app-level: the abbreviations already lived here for the
 * date formatter, and a calendar needs the full set. Weekday indices are
 * 0 = Monday … 6 = Sunday, matching cal_dates.
 */

/* Full month name, month 1-12 ("julio"). */
const char *os_time_month_name(int month);
/* Abbreviated month name, month 1-12 ("jul") — the one os_time_date() uses. */
const char *os_time_month_abbr(int month);

/* Full weekday name ("martes") and the 2-3 letter form for a grid header. */
const char *os_time_weekday_name(int weekday);
const char *os_time_weekday_short(int weekday);

/* First column of a calendar week: 0 = Monday, 6 = Sunday.
 *
 * A REGION rule, not a language one — which is why it is a setting rather than
 * a table keyed on the language. The same language splits both ways: en-GB
 * starts Monday and en-US Sunday, pt-PT Monday and pt-BR Sunday, es-ES Monday
 * and es-MX Sunday. No language we ship can decide this on its own. */
int os_time_week_start(void);

/* The preference behind it: -1 = automatic (follow the language, which for
 * every language we ship means Monday), 0 = Monday, 6 = Sunday. */
int  os_time_week_start_pref(void);
void os_time_set_week_start(int pref);

/* Format the current time / date into buf, honoring the prefs + timezone. */
void os_time_clock(char *buf, size_t n);
void os_time_date(char *buf, size_t n);

/* Same, for an arbitrary epoch timestamp: "<date> <clock>" in the chosen
 * date format and 12/24h style. */
void os_time_stamp(long long epoch, char *buf, size_t n);

#ifdef __cplusplus
}
#endif
