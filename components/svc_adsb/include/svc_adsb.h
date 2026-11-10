/*
 * svc_adsb — the 1090 MHz receiver and the aircraft it has heard.
 *
 * A SERVICE, NOT PART OF THE APP, for the reason svc_scan is one: the Air
 * traffic app hands an aircraft to Maps, and opening Maps closes the app. A receiver
 * owned by the app would stop the moment you asked to see an aircraft on the
 * map. So the receiver runs here until it is switched off, and the app and
 * Maps both read the one table.
 *
 * SWITCHED ON FOR THIS SESSION ONLY. The receiver borrows the LR2021 from
 * Meshtastic (board.h, "ADS-B on the LR2021"), so while it runs the mesh is
 * deaf and silent. A setting that survived a reboot would silence Meshtastic
 * on a device whose owner had long forgotten why. Off at every boot; started
 * and stopped by svc_air when the LR2021's air-traffic choice is ADS-B (the
 * app's sheet, the control-centre tile or Settings).
 *
 * IT GIVES WAY TO THE APP ON SCREEN. It claims the LR2021 in the background
 * (os_svc.h, "who has which chip"): an app that takes the radio sends it
 * waiting (SVC_ADSB_BUSY), and it listens again once the app lets go.
 *
 * Threads: the receiver's sink runs on the radio task and only appends frames
 * to a ring; svc_adsb_poll() folds them into the table on the UI task, which
 * is the only thread that reads the table.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "adsb_table.h"
#include "adsb_db.h"

#ifdef __cplusplus
extern "C" {
#endif

/* An aircraft not heard for this long is dropped. ADS-B repeats position
 * twice a second; a minute of silence is an aircraft that has gone. */
#define SVC_ADSB_TTL_MS 60000u

typedef enum {
    SVC_ADSB_OFF = 0,
    SVC_ADSB_LISTENING,
    SVC_ADSB_BUSY,          /* on, waiting: an app holds the LR2021 */
} svc_adsb_state_t;

/* The hardware can do it: an LR2021 is fitted and identified. */
bool svc_adsb_available(void);

bool svc_adsb_start(void);
void svc_adsb_stop(void);
bool svc_adsb_running(void);
svc_adsb_state_t svc_adsb_state(void);

/* Fold what the radio heard into the table; drop the silent. UI task only.
 * The app's timer and Maps' call it; so does a once-a-second OS tick, so the
 * table keeps up while neither is open. */
void svc_adsb_poll(uint32_t now_ms);
void svc_adsb_tick(void);

/* NULL until the receiver has first been switched on: the table is taken from
 * PSRAM then, so a board that never listens never pays for it. */
const adsb_table_t *svc_adsb_table(void);

typedef struct {
    uint32_t detections;     /* preamble detector firings, frames or not */
    uint32_t frames;         /* CRC-checked frames */
    uint32_t frames_min;     /* in the last 60 s */
    uint32_t lost;           /* dropped because the ring was full */
} svc_adsb_stats_t;
void svc_adsb_stats(svc_adsb_stats_t *out);

/* The receiver's own position, from the GNSS: what distances and the local
 * position decode are measured from. False with no recent fix. */
bool svc_adsb_reference(double *lat, double *lon);

/* --- the optional aircraft database on the card --------------------------
 *
 * Mode S says who an aircraft is (its address) but not what it is. The
 * registration and type come from a database on the card, which the device
 * downloads itself when asked and online: tar1090-db's export of the
 * Mictronics database (adsb_db.h has the format). Nothing is bundled with the
 * firmware -- the source states no licence to redistribute it -- so it is
 * fetched by its owner, from the public URL, on request. */
#define SVC_ADSB_DB_PATH "/sdcard/adsb/aircraft.bin"
#define SVC_ADSB_DB_URL  \
    "https://raw.githubusercontent.com/wiedehopf/tar1090-db/refs/heads/csv/aircraft.csv.gz"
/* The airlines, by ICAO designator: Mictronics' operators.json (readsb-protobuf,
 * GPL-3), fetched with the aircraft by the same button (adsb_db.h). */
#define SVC_ADSB_OPS_PATH "/sdcard/adsb/operators.bin"
#define SVC_ADSB_OPS_URL \
    "https://raw.githubusercontent.com/Mictronics/readsb-protobuf/dev/webapp/src/db/operators.json"

typedef struct {
    char reg[13];
    char type[5];            /* ICAO type designator, "A320" */
    char desc[28];
    bool military;
} svc_adsb_info_t;

/* Aircraft in the database on the card, 0 when there is none. */
uint32_t svc_adsb_db_count(void);
static inline bool svc_adsb_db_present(void) { return svc_adsb_db_count() > 0; }
/* Cached per address; the first miss costs a binary search on the card. */
bool svc_adsb_lookup(uint32_t icao, svc_adsb_info_t *out);

/* Airlines in the table on the card, 0 when there is none. */
uint32_t svc_adsb_ops_count(void);
/* The airline a callsign belongs to: false for a registration flown as a
 * callsign, an unknown designator, or no table. Cached per designator. */
bool svc_adsb_operator(const char *callsign, adsb_operator_t *out);

typedef enum {
    SVC_ADSB_DB_IDLE = 0,
    SVC_ADSB_DB_CHECKING,
    SVC_ADSB_DB_DOWNLOADING,
    SVC_ADSB_DB_OPERATORS,      /* the airlines, after the aircraft */
    SVC_ADSB_DB_DONE,
    SVC_ADSB_DB_FAILED,
    SVC_ADSB_DB_CANCELLED,
} svc_adsb_db_state_t;

/* Why it stopped, as something a person can act on. */
typedef enum {
    SVC_ADSB_DB_ERR_NONE = 0,
    SVC_ADSB_DB_ERR_OFFLINE,
    SVC_ADSB_DB_ERR_NO_CARD,
    SVC_ADSB_DB_ERR_HTTP,
    SVC_ADSB_DB_ERR_FORMAT,
    SVC_ADSB_DB_ERR_MEMORY,
    SVC_ADSB_DB_ERR_WRITE,
} svc_adsb_db_err_t;

typedef struct {
    svc_adsb_db_state_t state;
    svc_adsb_db_err_t   err;
    int                 pct;
    uint32_t            bytes, total;    /* compressed, as downloaded */
    uint32_t            rate_bps;        /* over the last second */
    int32_t             eta_s;           /* -1 when it cannot be said */
    uint32_t            entries;         /* records written so far */
    uint32_t            operators;       /* airlines written */
} svc_adsb_db_job_t;

/* What is on the card. `when` is the file's time, 0 when the clock was not
 * set as it was written -- present but undated, as Settings says. */
typedef struct {
    bool     present;
    uint32_t entries;
    uint32_t operators;
    uint32_t bytes;
    int64_t  when;
} svc_adsb_db_installed_t;

/* An IP connection is up: the button is offered only then. */
bool svc_adsb_db_online(void);
/* Start the download on a worker; Settings polls svc_adsb_db_job(). Leaving
 * the screen does not cancel it. */
bool svc_adsb_db_download(void);
bool svc_adsb_db_busy(void);
void svc_adsb_db_cancel(void);
void svc_adsb_db_job(svc_adsb_db_job_t *out);
void svc_adsb_db_installed(svc_adsb_db_installed_t *out);
/* Remove the file from the card. Refused while a download runs. */
bool svc_adsb_db_delete(void);
/* The worker says a new file is in place. */
void svc_adsb_db_changed(void);

#ifdef __cplusplus
}
#endif
