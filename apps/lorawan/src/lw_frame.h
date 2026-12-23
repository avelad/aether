/*
 * LoRaWAN frames as they cross the air: who a frame is for or from, its
 * counter, its port, and the network's commands sent in clear. Nothing is
 * decrypted and no integrity code is checked: both need keys the listener
 * does not have (docs/apps/LORAWAN.md).
 *
 * Pure functions over bytes, for host tests (test/host/test_lorawan.c).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LW_FRAME_MAX 255
#define LW_CMDS_MAX  8

typedef enum {
    LW_JOIN_REQUEST = 0,
    LW_JOIN_ACCEPT = 1,
    LW_DATA_UP = 2,
    LW_DATA_DOWN = 3,
    LW_DATA_UP_CONFIRMED = 4,
    LW_DATA_DOWN_CONFIRMED = 5,
    LW_REJOIN_REQUEST = 6,
    LW_PROPRIETARY = 7,
} lw_type_t;

/* A command of the network or a device's answer, by its id: the same id is
 * one thing going down and another going up. */
typedef struct {
    uint8_t cid;
    uint8_t len;
    uint8_t p[5];
} lw_cmd_t;

typedef struct {
    uint8_t type;   /* lw_type_t */
    bool up;        /* from a device; false: from the network */
    /* The bytes have the shape of a LoRaWAN frame going that way. A frame
     * whose shape is wrong is noise, damage the receiver could not see, or
     * another protocol. */
    bool sound;
    bool data;      /* addr to payload_len are there */
    uint32_t addr;  /* DevAddr */
    bool adr, ack, more; /* more: the network has more waiting (down) */
    uint16_t fcnt;  /* the counter's low 16 bits, all the air carries */
    int16_t port;   /* -1: no payload; 0: encrypted commands */
    uint8_t payload_len;
    /* The clear commands. Those of a LoRaWAN 1.1 network are encrypted and
     * read as unknown: cmds_rest says bytes were left that do not parse. */
    uint8_t cmd_count;
    bool cmds_rest;
    lw_cmd_t cmd[LW_CMDS_MAX];
    /* A join request, or a rejoin's DevEUI. Most significant byte first, as
     * they are printed. */
    bool join;
    uint8_t dev_eui[8];
    uint8_t join_eui[8]; /* JOIN_REQUEST only */
    uint16_t nonce;      /* DevNonce, or a rejoin's counter */
} lw_frame_t;

/* Takes a PHYPayload apart. `down` is how it was heard: with the polarity
 * gateways send in. Always fills `out`; false when there is nothing to it. */
bool lw_parse(const uint8_t *b, size_t len, bool down, lw_frame_t *out);

/* The network an address belongs to: how many bits its prefix has (its type
 * bits and the network's id), 0 for a prefix the standard does not use. */
int lw_addr_prefix_bits(uint32_t addr);

typedef enum {
    LW_NET_NAMED,   /* *name says whose it is */
    LW_NET_PRIVATE, /* the ranges anybody may use */
    LW_NET_UNKNOWN, /* unassigned, reserved or not in the table */
} lw_net_t;

/* Weak evidence: networks do use ranges that are not theirs. */
lw_net_t lw_net(uint32_t addr, const char **name);

/* A command's name in the specification, or NULL. */
const char *lw_cmd_name(uint8_t cid, bool up);

/* Europe's data rates (RP002, EU863-870): DR0..DR6, 0 when it is not one. */
int lw_eu_sf(uint8_t dr, int *bw_khz);

/* Seconds between a device's frames, from two of them and the counters they
 * carry, so that what was not heard in between counts too; 0 when the two do
 * not say (the same counter, or one that went back). */
uint32_t lw_interval_s(uint16_t fcnt_a, int64_t us_a, uint16_t fcnt_b, int64_t us_b);
