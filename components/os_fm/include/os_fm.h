/*
 * os_fm — broadcast FM radio, 87.5 to 108 MHz (API 1.7).
 *
 * For an app whose manifest names "fm" in `requires`: a board with an LR2021.
 * The firmware tunes the radio, turns the signal into sound, reads the name
 * and the text the station sends (RDS) and searches the band. The app draws
 * it, and says which station:
 *
 *     os_fm_play(97700000);                a station, or another one
 *     ...                                  in an lv_timer:
 *     os_fm_status_t st = {.size = sizeof st};
 *     os_fm_status(&st);                   what it hears
 *
 * The sound goes where the system's does, at the system's volume, and gives way
 * to an alarm for as long as it rings. Music stops when the radio starts. It
 * ends when the app closes.
 *
 * Meshtastic does not listen meanwhile: it is the same radio. Claim it
 * (os_chip_claim(OS_CHIP_LORA, id, false), os_svc.h) so the status bar says
 * who has it.
 *
 * All of it on the LVGL task; nothing here waits.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OS_FM_MIN_HZ  87500000u
#define OS_FM_MAX_HZ  108000000u
#define OS_FM_STEP_HZ 100000u
#define OS_FM_STEPS   206 /* from one end to the other, both included */

#define OS_FM_NAME_MAX  101 /* UTF-8, with its NUL */
#define OS_FM_TEXT_MAX  193
#define OS_FM_FOUND_MAX 48

typedef enum {
    OS_FM_OFF = 0,
    OS_FM_STARTING, /* the radio is on its way: a new station, or the first */
    OS_FM_PLAYING,
    OS_FM_SCANNING, /* silent while it lasts */
    OS_FM_FAILED,   /* the radio did not answer, or something else holds it */
} os_fm_state_t;

/* How well a station comes in, from the tone every stereo one sends: what it
 * measures is the sound's quality, not how strong the signal is. */
typedef enum {
    OS_FM_SIGNAL_NONE = 0, /* no station, or a mono one */
    OS_FM_SIGNAL_WEAK,     /* it is there, with noise */
    OS_FM_SIGNAL_GOOD,
} os_fm_signal_t;

typedef enum {
    OS_FM_ANT_FIXED = 0, /* a board with one antenna path */
    OS_FM_ANT_INTERNAL,  /* the LoRa one, far too short for this band */
    OS_FM_ANT_EXTERNAL,
} os_fm_antenna_t;

typedef struct {
    uint32_t size; /* set to sizeof(os_fm_status_t) before the call */
    os_fm_state_t state;
    uint32_t freq_hz;
    os_fm_signal_t signal;
    int16_t pilot_db; /* what `signal` comes from: 20 and up is a clean one; -127 not measured yet */
    bool sound;        /* false while playing: an alarm or another app has the speaker */
    os_fm_antenna_t antenna;

    /* What the station says of itself. */
    int16_t pty;               /* its programme type, 0-31 (IEC 62106, 0 = none); -1 unknown */
    char name[OS_FM_NAME_MAX]; /* "" until known */
    char text[OS_FM_TEXT_MAX]; /* "" for none */

    /* The search: first the band, a step at a time; then the names. */
    uint16_t scan_step; /* of OS_FM_STEPS */
    uint16_t found;     /* stations so far; os_fm_found() */
    uint16_t named;     /* of those, how many it has listened to for a name */
    bool scan_done;     /* the last search got to its end */
} os_fm_status_t;

typedef struct {
    uint32_t size; /* set to sizeof(os_fm_station_t) before the call */
    uint32_t freq_hz;
    int16_t pilot_db;
    int16_t pty;               /* -1 unknown */
    char name[OS_FM_NAME_MAX]; /* "" for one that did not say */
} os_fm_station_t;

/* Plays `freq_hz`, rounded to OS_FM_STEP_HZ; ends a search. False outside the
 * band, without the capability or without memory. */
bool os_fm_play(uint32_t freq_hz);
/* Searches the band: about 45 s, and up to 5 s more for each station found.
 * It ends in OS_FM_OFF, with `scan_done`; os_fm_play() or os_fm_stop() cut it
 * short and keep what it found. */
bool os_fm_scan(void);
void os_fm_stop(void);

/* False when `out->size` is not set. */
bool os_fm_status(os_fm_status_t *out);
/* Station `i` of the last search, by frequency. */
bool os_fm_found(int i, os_fm_station_t *out);
/* The last search's pilot_db at each step, -127 where it has not been: how many
 * were copied, OS_FM_STEPS at most. */
int os_fm_levels(int8_t *db, int max);

#ifdef __cplusplus
}
#endif
