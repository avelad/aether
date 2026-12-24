/*
 * What the weather and amateur satellites send and on which frequency. The
 * data is a selection of SatNOGS DB (db.satnogs.org), CC BY-SA 4.0: the
 * transmitters it has as active, looked up on 24 December 2026.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    SKY_TX_REPEATER, SKY_TX_LINEAR, SKY_TX_TELEMETRY, SKY_TX_BEACON, SKY_TX_APRS, SKY_TX_SSTV, SKY_TX_VOICE, SKY_TX_LRPT,
    SKY_TX_LRPT_2, SKY_TX_HRPT, SKY_TX_XBAND, SKY_TX_KINDS
} sky_tx_t;

typedef struct {
    uint32_t down, down_to; /* kHz; down_to only for a band, 0 without it */
    uint32_t up, up_to;     /* 0: it only sends */
    uint8_t kind;
    bool tone;              /* the repeater wants a tone of 67.0 Hz */
    const char *mode;       /* "FM", the same in every language */
} sky_line_t;

#define SKY_RADIO_LINES 4
typedef struct {
    int32_t norad;
    bool weather;
    const char *name;
    sky_line_t line[SKY_RADIO_LINES]; /* the first is the one to listen to */
} sky_radio_t;

#define SKY_RADIOS 21
extern const sky_radio_t SKY_RADIO[SKY_RADIOS];
/* NULL when it is not in the table. */
const sky_radio_t *sky_radio_of(int32_t norad);
