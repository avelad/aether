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

/* Load prefs, apply the saved timezone, and restore the clock from the
 * battery-backed RTC. Call once, early in boot (after nvs + os_i18n, before
 * any clock is shown). */
void os_time_init(void);

/* Adopt an authoritative UTC time (SNTP or GNSS): sets the system clock and
 * writes it back to the RTC so it survives the next power cycle. */
void os_time_set_utc(int64_t epoch);

/* True once the clock has a trustworthy value — from the RTC at boot, or from
 * a sync since. Callers use this to decide whether a time source is needed. */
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

/* Format the current time / date into buf, honoring the prefs + timezone. */
void os_time_clock(char *buf, size_t n);
void os_time_date(char *buf, size_t n);

/* Same, for an arbitrary epoch timestamp: "<date> <clock>" in the chosen
 * date format and 12/24h style. */
void os_time_stamp(long long epoch, char *buf, size_t n);

#ifdef __cplusplus
}
#endif
