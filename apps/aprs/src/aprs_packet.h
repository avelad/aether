/*
 * APRS packets as LoRa carries them: "<\xFF\x01" and then the TNC2 text,
 * "CALL>DEST,PATH:information" (APRS 1.0.1, its 1.1 and 1.2 addenda and the
 * frequency format of aprs.org/info/freqspec.txt). No LVGL, no radio, no
 * card: test/host/test_aprs.c runs it.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define APRS_CALL_LEN    12 /* "N0CALL-10" and its NUL, with room */
#define APRS_COMMENT_LEN 96
#define APRS_INFO_MAX    256

typedef enum {
    APRS_OTHER = 0, /* a kind this does not read: telemetry, queries... */
    APRS_POSITION,
    APRS_OBJECT,    /* something the sender speaks of: a repeater, a net */
    APRS_STATUS,
    APRS_WEATHER,   /* weather without a position */
    APRS_MESSAGE,
} aprs_kind_t;

typedef enum {
    APRS_MODE_UNKNOWN = 0,
    APRS_MODE_FM,
    APRS_MODE_DSTAR,
    APRS_MODE_DMR,
    APRS_MODE_C4FM,
    APRS_MODE_NXDN,
    APRS_MODE_P25,
    APRS_MODE_M17,
    APRS_MODE_TETRA,
} aprs_mode_t;

typedef enum { APRS_TONE_UNKNOWN = 0, APRS_TONE_OFF, APRS_TONE_CTCSS, APRS_TONE_DCS, APRS_TONE_1750 } aprs_tone_t;

/* What of the packet is there. */
enum {
    APRS_HAS_POS = 1u << 0,
    APRS_HAS_MOVE = 1u << 1, /* course and speed */
    APRS_HAS_ALT = 1u << 2,
    APRS_HAS_TEMP = 1u << 3,
    APRS_HAS_HUM = 1u << 4,
    APRS_HAS_PRESS = 1u << 5,
    APRS_HAS_WIND = 1u << 6,
    APRS_HAS_GUST = 1u << 7,
    APRS_HAS_RAIN1 = 1u << 8,
    APRS_HAS_RAIN24 = 1u << 9,
    APRS_HAS_FREQ = 1u << 10,
    APRS_HAS_SHIFT = 1u << 11,
    APRS_HAS_RANGE = 1u << 12,
    APRS_HAS_BATT = 1u << 13,
    APRS_WEATHER_BITS = 0x3F8,
};

typedef struct {
    aprs_kind_t kind;
    char from[APRS_CALL_LEN];  /* who wrote it; inside a third-party packet, its author */
    char relay[APRS_CALL_LEN]; /* whose signal it was, when not the author's */
    char name[APRS_CALL_LEN];  /* the object's, or `from` */
    bool killed;               /* the object is announced as gone */
    uint32_t has;
    char table, code;          /* the symbol; 0 when it carries none */
    double lat, lon;
    uint16_t course;           /* degrees, 0 = not known */
    float speed_kmh;
    float alt_m;
    float temp_c;
    uint8_t humidity;
    float press_hpa;
    uint16_t wind_dir;
    float wind_kmh, gust_kmh;
    float rain1_mm, rain24_mm;
    uint32_t freq_hz;          /* where to listen */
    bool freq_in_name;         /* the object is named after it */
    int32_t shift_hz;          /* what to add to it to transmit */
    aprs_mode_t mode;
    aprs_tone_t tone;
    uint16_t tone_x10;         /* CTCSS in tenths of Hz, or the DCS code */
    float range_km;
    uint16_t batt_mv;
    char comment[APRS_COMMENT_LEN]; /* or the status: UTF-8, safe to draw */
    uint32_t hash;             /* of author and information: the same through any path */
} aprs_packet_t;

/* False when it is not an APRS packet: no header, or a callsign or a path
 * that is not one. */
bool aprs_parse(const uint8_t *raw, size_t len, aprs_packet_t *out);

/* The TNC2 text of a packet, or all of it when it has no header, as UTF-8 that
 * can be drawn: what is not is '?'. */
void aprs_text(const uint8_t *raw, size_t len, char *out, size_t cap);

/* What a symbol stands for. */
typedef enum {
    APRS_SYM_STATION = 0,
    APRS_SYM_CAR,
    APRS_SYM_TRUCK,
    APRS_SYM_MOTORBIKE,
    APRS_SYM_BIKE,
    APRS_SYM_PERSON,
    APRS_SYM_HOUSE,
    APRS_SYM_BOAT,
    APRS_SYM_AIRCRAFT,
    APRS_SYM_BALLOON,
    APRS_SYM_WEATHER,
    APRS_SYM_DIGI,
    APRS_SYM_IGATE,
    APRS_SYM_REPEATER,
    APRS_SYM_COUNT,
} aprs_sym_t;

aprs_sym_t aprs_symbol(char table, char code);

/* Whether it announces a voice repeater: its frequency, and that it is one. */
bool aprs_is_repeater(const aprs_packet_t *p);
