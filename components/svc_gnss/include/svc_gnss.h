/*
 * svc_gnss — owns the GNSS receiver: drains NMEA from the board and keeps a
 * parsed snapshot (fix + satellites) that any app can read.
 *
 * The parser is deliberately free of hardware and LVGL so it can be exercised
 * on the host with captured sentences — the one piece of this project that is
 * testable without the board.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 32 was one constellation's worth. Outdoors with GPS, GLONASS and BeiDou all
 * reporting there are comfortably more than that in view, and the list simply
 * stopped -- whichever constellation arrived once the array was full had no
 * room left and vanished from the sky view. */
#define GNSS_MAX_SATS 48

typedef enum {
    GNSS_FIX_NONE = 0,
    GNSS_FIX_2D,
    GNSS_FIX_3D,
} gnss_fix_t;

typedef enum {
    GNSS_CONS_UNKNOWN = 0,
    GNSS_CONS_GPS,        /* $GP — NAVSTAR */
    GNSS_CONS_GLONASS,    /* $GL */
    GNSS_CONS_GALILEO,    /* $GA */
    GNSS_CONS_BEIDOU,     /* $GB/$BD */
    /* Reported inside $GPGSV by this receiver, numbered 193..199, and not GPS.
     * Without it the sky view called a QZSS satellite NAVSTAR. */
    GNSS_CONS_QZSS,
} gnss_cons_t;

typedef struct {
    uint16_t    prn;
    uint8_t     elevation;   /* degrees, 0..90            */
    uint16_t    azimuth;     /* degrees, 0..359           */
    uint8_t     cno;         /* C/N0 in dB-Hz, 0 = no signal */
    gnss_cons_t cons;
    bool        used;        /* counted in the current fix */
} gnss_sat_t;

typedef struct {
    gnss_fix_t fix;
    bool       valid;        /* RMC reported a valid fix   */
    double     lat, lon;     /* degrees, signed            */
    float      altitude_m;
    float      speed_kmh;
    float      course_deg;
    float      hdop, pdop, vdop;
    int        sats_used;
    int        sats_in_view;
    /* UTC from the receiver; 0 when not yet known. */
    int        year, month, day, hour, minute, second;
} gnss_state_t;

/* Parser (pure, no hardware): feed bytes, read the accumulated state. */
typedef struct gnss_parser gnss_parser_t;

gnss_parser_t *gnss_parser_create(void);
void           gnss_parser_destroy(gnss_parser_t *p);
/* Feed raw NMEA; complete sentences update the state as they arrive. */
void           gnss_parser_feed(gnss_parser_t *p, const char *data, size_t len);
void           gnss_parser_state(const gnss_parser_t *p, gnss_state_t *out);
/* UTC calendar fields -> Unix epoch seconds, with no dependence on the current
 * timezone (newlib has no timegm). Returns 0 when the date is not usable. */
int64_t gnss_utc_to_epoch(const gnss_state_t *st);

/* Copies up to `max` satellites; returns how many were written. */
int            gnss_parser_sats(const gnss_parser_t *p, gnss_sat_t *out, int max);

/* --- service + power policy ---
 * The receiver is a real battery draw, so it only runs when something wants it:
 *   - a user toggle (control centre) gates everything;
 *   - apps take a hold while open, and on release the receiver lingers for
 *     GNSS_LINGER_S so re-entering an app is a warm start, not a re-acquire;
 *   - at boot it may run briefly, only to set the clock when nothing else can.
 */
#define GNSS_LINGER_S 120

void svc_gnss_start(void);          /* start the supervisor task (idle-cheap) */
void svc_gnss_stop(void);
bool svc_gnss_running(void);        /* the receiver is powered right now */

/* User preference, persisted. Off means GPS-backed apps stay shut. */
bool svc_gnss_enabled(void);
void svc_gnss_set_enabled(bool on);

/* Apps hold the receiver while they need a fix. */
void svc_gnss_acquire(void);
void svc_gnss_release(void);

/* Receiver configuration, persisted and re-applied on every power-up. */
/* 0 = hot, 1 = warm, 2 = cold. Diagnostic aid when a fix won't come. */
void svc_gnss_restart(int mode);

/* Ask for a one-shot clock sync from GNSS (no-op if the clock already looks
 * set). Call at boot when no network time source is available. */
/* --- recording ---
 *
 * WRITE EVERY SENTENCE THE RECEIVER SENDS TO THE microSD.
 *
 * A GNSS fault only shows itself where there is sky, and that is exactly where
 * the device has no cable attached. Days went into inferring this receiver's
 * behaviour from a screen two layers above the wire, and the first capture
 * taken off the UART settled more than all of it. This is that capture,
 * without the cable: leave it recording, walk outside, bring the card back.
 *
 * Recording keeps the receiver powered on its own -- with the app closed and
 * the screen off -- because a log that stops when the screen does would record
 * the one situation nobody is asking about. Files land in /sdcard/gnss and are
 * capped, so an afternoon in a pocket cannot fill the card.
 */
typedef enum {
    SVC_GNSS_LOG_OFF = 0,
    SVC_GNSS_LOG_STARTING,   /* asked for; the GNSS task has not opened it yet */
    SVC_GNSS_LOG_ON,
    SVC_GNSS_LOG_FULL,       /* hit the cap and closed itself, file is good    */
    SVC_GNSS_LOG_ERROR,      /* no card, or the file would not open            */
} svc_gnss_log_state_t;

/* Asking is not opening: the file is opened on the GNSS task, so that every
 * access to it happens on one task and none of it lands on the UI. Poll
 * svc_gnss_log_state() to see whether it took. */
void svc_gnss_set_logging(bool on);

svc_gnss_log_state_t svc_gnss_log_state(void);
bool        svc_gnss_logging(void);    /* STARTING or ON */
const char *svc_gnss_log_name(void);   /* "" until the file exists */
size_t      svc_gnss_log_bytes(void);

void svc_gnss_request_time_sync(void);
bool svc_gnss_time_synced(void);
void svc_gnss_state(gnss_state_t *out);
int  svc_gnss_sats(gnss_sat_t *out, int max);

#ifdef __cplusplus
}
#endif
