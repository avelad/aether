/*
 * The Sensors app's decoders: level runs in, readings out. Every run goes to
 * each of Flipper's Weather Station protocols (OOK, libraries/flipper-weather-
 * station) and to the TPMS Reader's engine (OOK or FSK, libraries/flipper-
 * tpms); what any of them decodes comes back as an sn_reading_t.
 *
 * Plain C with no firmware calls, so the host tests run it as the app does.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    SN_WEATHER, /* a weather station's sensor */
    SN_TYRE,    /* a tyre's pressure sensor */
} sn_kind_t;

#define SN_NONE_U8 0xFFu

typedef struct {
    sn_kind_t kind;
    const char *model;    /* the protocol's own name: "Nexus-TH", "Schrader EG53MA4" */
    uint32_t id;
    bool has_id;
    uint8_t channel;      /* SN_NONE_U8: none */
    uint8_t battery_low;  /* 0 good, 1 low, SN_NONE_U8: not sent */
    uint8_t humidity;     /* %, SN_NONE_U8: none */
    uint8_t button;       /* SN_NONE_U8: none */
    bool has_temp;
    float temp_c;
    bool has_pressure;
    float pressure_bar;   /* tyres: gauge pressure as the sensor sends it */
    uint64_t data;        /* the bits the protocol kept, up to 64 */
    uint8_t bits;
} sn_reading_t;

typedef void (*sn_on_reading)(const sn_reading_t *r, void *ctx);

typedef struct sn_decode sn_decode_t;

/* NULL when out of memory. `fsk`: the TPMS engine's slicer takes FSK chips
 * (the Weather Station protocols are OOK and hear only an OOK session). */
sn_decode_t *sn_decode_new(bool fsk, sn_on_reading on, void *ctx);
void sn_decode_free(sn_decode_t *d);

/* Signed microseconds, positive at the high level (carrier on, or the upper
 * frequency); consecutive runs of one level add up. One burst at a time;
 * sn_decode_end() after each feeds the silence after it (at least 100 ms,
 * which closes the frames that end on silence) and clears every decoder. */
void sn_decode_feed(sn_decode_t *d, const int32_t *runs, size_t n);
void sn_decode_end(sn_decode_t *d);

/* How many protocols each family holds, for the app's About text. */
int sn_decode_weather_count(void);
int sn_decode_tyre_count(void);
