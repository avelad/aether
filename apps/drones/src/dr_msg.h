/*
 * What a DroneID frame says. The older drones send their telemetry in the
 * clear; the newer ones a wrapped key and telemetry under it, of which only
 * the session's identifier can be read; and those on the ground, frames with
 * nothing in them.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "dr_code.h"

typedef enum {
    DR_MSG_NONE,      /* no frame, or one nobody could read */
    DR_MSG_EMPTY,
    DR_MSG_OPEN,      /* telemetry, fields below */
    DR_MSG_ENCRYPTED, /* `session` */
    DR_MSG_OTHER,     /* a sound frame of a kind not known */
} dr_msg_kind_t;

typedef struct {
    dr_msg_kind_t kind;
    uint8_t session[4];
    /* DR_MSG_OPEN */
    char serial[17];
    uint8_t product;
    bool in_air, motors;
    bool has_position, has_height, has_speed, has_pilot;
    float height_m;  /* over where it took off */
    float speed_ms;  /* over the ground */
    double lat, lon, pilot_lat, pilot_lon;
} dr_msg_t;

void dr_parse(dr_code_t code, const uint8_t block[DR_BLOCK], dr_msg_t *m);

/* The aircraft's name for a product code; NULL for one not known. */
const char *dr_model(uint8_t product);
/* Its generation of radio, 2 or 3; 0 when not known. */
int dr_generation(uint8_t product);
/* Metres between two points. */
float dr_distance_m(double lat1, double lon1, double lat2, double lon2);
