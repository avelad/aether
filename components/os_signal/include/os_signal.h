/*
 * os_signal — how strong a signal is, drawn the same way in every app.
 *
 * Four bars and, under them, the reading with its unit. The bars answer "how
 * good is it" for a person who cannot place a dBm; the figure is for the one
 * who can. Green is three or four bars, amber two, grey one: a weak signal is
 * not an error, so it is never red (docs/components/signal.md).
 *
 * WHAT IS GOOD DEPENDS ON THE RADIO. -75 dBm is a poor Wi-Fi network and an
 * excellent LoRa packet, so the caller names the kind and the steps live here.
 * An app whose receiver gives a scale of its own (decibels over the noise, a
 * pilot tone) works out the level and hands it over with os_signal_set_level.
 */
#pragma once

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    OS_SIGNAL_WIFI, /* dBm */
    OS_SIGNAL_BLE,  /* dBm */
    OS_SIGNAL_LORA, /* dBm; spread spectrum: Meshtastic, LoRaWAN, APRS, FANET */
    OS_SIGNAL_FSK,  /* dBm; narrow-band packets: wM-Bus, FLARM, ADS-L */
    OS_SIGNAL_OOK,  /* dBm; remotes, sensors, ADS-B */
    OS_SIGNAL_GNSS, /* C/N0, dB-Hz */
} os_signal_kind_t;

#define OS_SIGNAL_MAX 4

/* 1 (barely there) to 4 (excellent). 0 only for a value that is no number. */
int os_signal_level(os_signal_kind_t kind, float value);

/* The colour that goes with a level, for a graph or a bar of the app's own. */
uint32_t os_signal_color(int level);

/* The four bars alone, 38 x 28 px, for a place that has its own label. */
lv_obj_t *os_signal_bars(lv_obj_t *parent);
void os_signal_bars_set(lv_obj_t *bars, int level);

/* The bars over the reading, both against the right edge: the last column of a
 * list row. Taps go to the row. It starts with no signal. */
lv_obj_t *os_signal_create(lv_obj_t *parent);
void os_signal_set(lv_obj_t *signal, os_signal_kind_t kind, float value);
void os_signal_set_level(lv_obj_t *signal, int level, const char *reading);
void os_signal_set_none(lv_obj_t *signal); /* not heard now: no bars and a dash */

#ifdef __cplusplus
}
#endif
