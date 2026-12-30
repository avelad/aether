/*
 * os_fmt — how a figure is written on screen, in the system's language.
 *
 * One function per kind of figure, so the same reading looks the same in every
 * app: the decimal mark, the space before the unit, the rounding and the words
 * for a time gone by belong here (docs/components/figures.md).
 *
 * Every function writes at most `cap` bytes, always terminated, and may be
 * called from any task.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The decimal mark: '.' in English, ',' in the other five languages. */
char os_fmt_mark(void);

/* `v` with at most `max_dec` decimals (0 to 6) and at least `min_dec`: zeros
 * past `min_dec` are dropped. The same value for both gives a figure that does
 * not change width while it moves. "—" when v is not a finite number. */
void os_fmt_num(char *out, size_t cap, double v, int min_dec, int max_dec);

/* The number and its unit: "21,4 °C". `dec` decimals, always. */
void os_fmt_unit(char *out, size_t cap, double v, int dec, const char *unit);

/* Received power, to the whole decibel: "-67 dBm". */
void os_fmt_dbm(char *out, size_t cap, double dbm);

/* A share: "87 %", or "87%" in the languages that write it closed. */
void os_fmt_percent(char *out, size_t cap, double v, int dec);

/* A frequency in MHz, from Hz: "433,92 MHz". Decimals as os_fmt_num. */
void os_fmt_mhz(char *out, size_t cap, uint32_t hz, int min_dec, int max_dec);

/* A distance on the ground: "850 m", "2,3 km", "14 km". */
void os_fmt_distance(char *out, size_t cap, double metres);

/* A latitude and longitude, with `dec` decimals: "40.41678, -3.70379". Where
 * the decimal mark is a comma, a semicolon parts them. */
void os_fmt_coords(char *out, size_t cap, double lat, double lon, int dec);

/* A size: "512 B", "18 kB", "1,4 MB", "2,0 GB". Units of 1024. */
void os_fmt_bytes(char *out, size_t cap, uint64_t bytes);

/* A transfer under way: "1,2 de 4,8 MB · 350 kB/s · quedan 10 s". The size in
 * the total's unit; without the total (0) just what has arrived, and without
 * the rate (0) no rate nor time left. */
void os_fmt_transfer(char *out, size_t cap, uint64_t done, uint64_t total, uint32_t bytes_per_s);

/* How fast a transfer goes, for one that only counts its bytes. Zeroed before
 * the first call; called as often as the screen is painted, it answers with
 * the rate of the last full second, so a stall reads as a stall. */
typedef struct {
    uint64_t done;
    int64_t at_us;
    uint32_t bytes_per_s;
} os_fmt_rate_t;
uint32_t os_fmt_rate(os_fmt_rate_t *r, uint64_t done, int64_t now_us);

/* A length of time in its largest unit: "5 s", "4 min", "2 h", "3 días". */
void os_fmt_span(char *out, size_t cap, int64_t seconds);

/* How long ago: "ahora" under five seconds, then "hace 5 min". "—" for a time
 * that is not known (negative). Lower case: it follows other text. */
void os_fmt_ago(char *out, size_t cap, int64_t seconds);

#ifdef __cplusplus
}
#endif
