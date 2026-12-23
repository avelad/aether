/*
 * The stations, objects and repeaters heard, and the file they are kept in.
 * No LVGL, no radio, no card: the app reads and writes the bytes, and
 * test/host/test_aprs.c runs the rest.
 *
 * An entry stays in its place while it lives, so its index can be held on to.
 */
#pragma once

#include "aprs_packet.h"

#define APRS_ENTRIES_MAX 400
#define APRS_KEEP_DAYS   30
#define APRS_GAPS_MAX    5

/* What the file keeps, as it is in memory: every field has its width and none
 * is padded, so a board and the simulator write the same bytes. */
typedef struct {
    int64_t heard;       /* Unix time, 0 = not known */
    int64_t first;
    uint32_t has;        /* APRS_HAS_* */
    uint32_t count;
    int32_t lat_e6, lon_e6;
    uint32_t freq_hz;
    int32_t shift_hz;
    float speed_kmh, alt_m, temp_c, press_hpa, wind_kmh, gust_kmh, rain1_mm, rain24_mm, range_km;
    uint16_t course, wind_dir, tone_x10, batt_mv;
    uint16_t gap_s[APRS_GAPS_MAX]; /* between its last positions, the newest first */
    int16_t rssi_x2;
    int8_t snr_x4;
    uint8_t object, repeater, unsure; /* unsure: `heard` is the latest it can have been */
    uint8_t mode, tone, humidity;
    char table, code;
    char name[APRS_CALL_LEN];
    char by[APRS_CALL_LEN];  /* an object's author */
    char via[APRS_CALL_LEN]; /* whose signal it was; empty = its own */
    char comment[APRS_COMMENT_LEN];
    char status[APRS_COMMENT_LEN];
    uint8_t spare[3];
} aprs_saved_t;

typedef struct {
    aprs_saved_t s;
    bool used;
    /* This session's, in esp_timer microseconds; 0 = not in this one. */
    int64_t heard_us, first_us, pos_us;
    uint32_t hash;
    int64_t hash_us;
} aprs_entry_t;

typedef struct {
    aprs_entry_t e[APRS_ENTRIES_MAX];
    int slots; /* the used ones are below this */
} aprs_store_t;

typedef struct {
    int64_t us;   /* esp_timer */
    int64_t unix; /* 0 while the clock is not set */
    int16_t rssi_x2;
    int8_t snr_x4;
} aprs_heard_t;

/* Adds what a packet says. Its entry's index, or -1 when it names none: an
 * object that is gone. `keep` is an entry not to give up when full, or -1. */
int aprs_store_add(aprs_store_t *st, const aprs_packet_t *p, const aprs_heard_t *h, int keep);

int aprs_store_find(const aprs_store_t *st, const char *name, bool object);
int aprs_store_count(const aprs_store_t *st, bool repeaters);

/* Seconds since it was heard, or -1 when that is not known. */
int64_t aprs_store_age(const aprs_entry_t *e, int64_t now_us, int64_t now_unix);
/* Seconds between its positions, or 0. */
uint32_t aprs_store_interval(const aprs_entry_t *e);

/* Dates what was heard before the clock was set. */
void aprs_store_date(aprs_store_t *st, int64_t now_us, int64_t now_unix);
/* Lets go of what has not been heard for APRS_KEEP_DAYS. True when some was. */
bool aprs_store_expire(aprs_store_t *st, int64_t now_us, int64_t now_unix, int keep);

/* The file. encode() returns its length, at most aprs_store_size(). decode()
 * empties the store first; false when the bytes are not a whole file. */
size_t aprs_store_size(const aprs_store_t *st);
size_t aprs_store_encode(const aprs_store_t *st, uint8_t *out);
bool aprs_store_decode(aprs_store_t *st, const uint8_t *in, size_t len, int64_t now_unix);
#define APRS_FILE_MAX (16 + APRS_ENTRIES_MAX * sizeof(aprs_saved_t))
