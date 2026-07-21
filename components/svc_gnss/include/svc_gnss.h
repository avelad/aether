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

#define GNSS_MAX_SATS 32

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
/* Copies up to `max` satellites; returns how many were written. */
int            gnss_parser_sats(const gnss_parser_t *p, gnss_sat_t *out, int max);

/* Service: background task draining the receiver into a shared snapshot. */
void svc_gnss_start(void);
void svc_gnss_stop(void);
bool svc_gnss_running(void);
void svc_gnss_state(gnss_state_t *out);
int  svc_gnss_sats(gnss_sat_t *out, int max);

#ifdef __cplusplus
}
#endif
