/*
 * Invented drones for the Drone Detector's tests: what a receiver would
 * sample of their DroneID frames, written from the transmitter's side of the
 * published description (EdwardBlair/dji-droneid-spec, RF_PHY.md).
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define AIR_BLOCK 173
#define AIR_CODED 7200

typedef struct {
    bool nine;            /* the older frames' ninth symbol, sent first */
    double cr[9 * 600], ci[9 * 600]; /* the carriers of each symbol */
} air_frame_t;

/* The coded, scrambled bits of a block. */
void air_code(const uint8_t block[AIR_BLOCK], uint8_t bits[AIR_CODED]);
void air_frame(const uint8_t block[AIR_BLOCK], bool nine, air_frame_t *f);
/* Adds it to n samples at 16 MS/s, the frame's eight symbols starting `at`
 * samples in (any fraction), hz off the centre, with an echo if asked. */
void air_add(const air_frame_t *f, float *iq, int n, double at, double hz, double gain, bool echo);

/* A stretch of the video link (huangjiansheng321-cloud/dji-drone-ocusync-research):
 * symbols of `carriers` carriers `apart` Hz from each other, their prefixes 72
 * parts in 1024 of one, starting `at` samples in and until the end. Symbols 0,
 * 3, 10, 16 and 23 are Zadoff-Chu of `root`, or none with 0. */
void air_link(float *iq, int n, double at, double hz, double gain, int carriers, double apart, int root);

/* Messages, whole: length, contents, CRC16, zeros. */
typedef struct {
    const char *serial;
    int product, state;
    double lat, lon, pilot_lat, pilot_lon;
    int altitude_m, height_dm, north, east;
} air_open_t;
void air_open(const air_open_t *o, uint8_t block[AIR_BLOCK]);
void air_encrypted(bool key, const uint8_t session[4], uint32_t salt, uint8_t block[AIR_BLOCK]);
