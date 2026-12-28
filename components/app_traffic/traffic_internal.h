/*
 * The seam between the Air traffic shell (traffic.c) and the three sources
 * it lists: Remote ID (traffic_rid.c), ADS-B (traffic_adsb.c) and the 868 MHz
 * beacons (traffic_868.c).
 *
 * Each source turns its own table into list ITEMS, already formatted in its
 * own words, and owns its own detail screen. The shell sorts the items, keeps
 * one reconciled row per item, draws them on the radar, and knows nothing of
 * any protocol. A string table per file, because a file with two cannot have
 * two functions called T().
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "os_air_marker.h"
#include "os_signal.h"

typedef enum {
    TR_RID = 0,
    TR_ADSB,
    TR_FLARM,
    TR_ADSL,
    TR_FANET,
    TR_SRC_COUNT,
} tr_src_t;

typedef struct {
    uint8_t src;            /* tr_src_t */
    uint32_t id;             /* ADS-B: ICAO address; 868: svc_air address */
    char key[24];        /* Remote ID: rid_key() */
    char title[40];
    bool title_dim;      /* an address standing in for a name */
    air_mark_t mark;
    char sub[80];
    bool sub_has_model; /* the specific model takes precedence over the generic type */
    char alt[40];        /* primary line, right */
    uint32_t alt_colour;
    char where[48];      /* secondary line, right; empty when there is nothing to add */
    bool where_warn;     /* "no position", in amber */
    os_signal_kind_t signal; /* which steps `rssi` is read against */
    float rssi;          /* dBm */
    bool alarm;          /* an emergency: the row's border says so */
    /* For the radar and the sort. */
    bool has_pos;
    double lat, lon;
    bool has_track;
    float track_deg;
    uint32_t colour;         /* the list and radar markers */
    char radar_name[24];
    char radar_alt[8];
    uint32_t age_ms;
} tr_item_t;

/* Fill up to `cap` items from the source's table; how many. `ref` says
 * whether the receiver's own position (rlat, rlon) is known. */
size_t traffic_rid_items(tr_item_t *out, size_t cap, bool ref, double rlat, double rlon, uint32_t now);
size_t traffic_adsb_items(tr_item_t *out, size_t cap, bool ref, double rlat, double rlon, uint32_t now);
size_t traffic_868_items(tr_item_t *out, size_t cap, bool ref, double rlat, double rlon, uint32_t now);

/* Push the source's detail over the app. */
void traffic_rid_open(const char *key);
void traffic_adsb_open(uint32_t icao);
void traffic_868_open(uint8_t proto, uint32_t addr);
void traffic_868_register(void);

/* ADS-B keeps a trail per aircraft; drawn under the radar's markers. */
void traffic_adsb_trails(
    lv_layer_t *layer, int32_t cx, int32_t cy, double scale, double rlat, double rlon, double range_m);

/* The Maps seams and the drone announcer; called once from the app's register. */
void traffic_rid_register(void);
void traffic_adsb_register(void);

/* Each detail's teardown, for when the app goes with a detail still open. */
void traffic_rid_detail_destroy(void);
void traffic_adsb_detail_destroy(void);
void traffic_868_detail_destroy(void);

/* The receiver's own position, from the GNSS (svc_adsb_reference()). */
bool traffic_reference(double *lat, double *lon);

/* The app's id: the claim on the LR2021 and the notifications use it too. */
#define TRAFFIC_APP_ID "traffic"
