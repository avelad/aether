/* What the FM radio keeps on the card: where it was, the favourites and the
 * last search (docs/apps/FM.md). */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "os_fm.h"

#define FM_NAME_BYTES 64 /* UTF-8, with its NUL */
#define FM_FAVS_MAX   24

typedef struct {
    uint32_t hz;
    int16_t pty; /* -1 unknown */
    int16_t pilot_db;
    char name[FM_NAME_BYTES]; /* "" for none */
} fm_station_t;

typedef struct {
    fm_station_t favs[FM_FAVS_MAX]; /* by frequency; the names are the person's */
    int favs_n;
    fm_station_t found[OS_FM_FOUND_MAX]; /* by frequency; the names are the stations' */
    int found_n;
    int8_t levels[OS_FM_STEPS];
    int64_t when; /* the last search, epoch; 0 for a clock not set, -1 never */
    uint32_t hz;
    bool notice_seen;
} fm_store_t;

extern fm_store_t g_fm;

void fm_store_load(void);
/* The last search again; false when there is none. */
bool fm_store_load_search(void);
void fm_store_save_state(void);
void fm_store_save_favs(void);
void fm_store_save_search(void);

/* NULL when there is none on `hz`. */
fm_station_t *fm_fav(uint32_t hz);
fm_station_t *fm_found(uint32_t hz);
/* False when there is no room for another. */
bool fm_fav_put(uint32_t hz, const char *name, int16_t pty);
void fm_fav_remove(uint32_t hz);

/* A copy that never ends in half a character. */
void fm_copy(char *out, const char *in, size_t cap);
