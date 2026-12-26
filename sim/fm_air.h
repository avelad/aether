/*
 * A made-up FM band as the LR2021 would hand it over: for the simulator
 * (fm_sim.c) and test/host/test_fm.c.
 *
 * It is an encoder written from the standards, not from the decoder it is
 * heard by: stereo multiplex with its 19 kHz pilot, RDS groups with their check
 * words (IEC 62106), 75 kHz of deviation, noise, and a clock that can be off.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FM_AIR_RATE 250000

typedef struct {
    uint32_t hz;
    float amplitude;      /* of 127; the noise is separate */
    bool mono;            /* no pilot, no RDS */
    const char *names[4]; /* eight characters each, in turn; none = no RDS */
    const char *text;
    uint8_t pty;
    uint16_t pi;
    float ppm; /* its clock's error: pilot, subcarrier and bits together */
    float tone_hz;
} fm_air_station_t;

typedef struct {
    const fm_air_station_t *st;
    double carrier, base; /* turns; seconds */
    int bit_at;
    uint8_t bits[104];
    uint32_t group;
    double bit_turn;
    bool level;
} fm_air_voice_t;

typedef struct {
    const fm_air_station_t *stations;
    int n;
    float noise; /* per axis, of 127 */
    uint32_t seed;
    uint32_t hz;
    fm_air_voice_t voice[3];
    int voices;
} fm_air_t;

void fm_air_tune(fm_air_t *a, uint32_t hz);
/* `pairs` more of what is received at the tuned frequency. */
void fm_air_read(fm_air_t *a, int8_t *iq, size_t pairs);
/* One block with its check word; `which` 0-3. */
uint32_t fm_air_block(uint16_t data, int which);
