/*
 * svc_vendor — fetch the vendor tables onto the device itself.
 *
 * WHAT WAS WRONG WITH THE OLD WAY. The tables were built by
 * tools/fetch-vendor-db.py on a laptop and then pushed into the flash partition
 * by reading the whole 5.9 MB back with esptool, adding two files to the image
 * with littlefs-python, and writing it again. It is documented, it works, it
 * was done once -- and it is the only procedure in this project that asks
 * somebody to rewrite the partition their alarms and contacts live in. IEEE
 * publishes new assignments every week; a table that costs that much to refresh
 * is a table that is never refreshed.
 *
 * SO THE DEVICE DOES IT. Four megabytes of CSV and two hundred kilobytes of
 * YAML come in over the network, and what lands in /store is the same two files
 * the tool produces -- the same format, and byte for byte the same content on
 * the same input, which the builder's tests and one comparison against the real
 * registries establish. Two implementations of a format that agree on 900 KB of
 * real data is a stronger statement than either one alone.
 *
 * IT NEEDS A NETWORK AND SAYS SO. There is no point starting a four-megabyte
 * download to discover at the first read that this device has never had an
 * address; svc_net is asked first, and "no connection" is its own answer rather
 * than a timeout twenty seconds later.
 *
 * NOTHING HERE RUNS ON THE UI TASK. A worker owns the download, the parse and
 * the write; the screen reads the progress below and draws it.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VENDOR_IDLE = 0,
    VENDOR_CHECKING,      /* is there a network at all */
    VENDOR_FETCH_OUI,
    VENDOR_FETCH_COMPANY,
    VENDOR_WRITING,
    VENDOR_DONE,
    VENDOR_FAILED,
    VENDOR_CANCELLED,
} vendor_state_t;

/* Why it stopped. The distinction is what a person can act on: "no connection"
 * means fix the network, "not enough room" means delete something, and "the
 * format moved" means this build needs updating and no amount of retrying will
 * help. */
typedef enum {
    VENDOR_ERR_NONE = 0,
    VENDOR_ERR_OFFLINE,
    VENDOR_ERR_HTTP,
    VENDOR_ERR_FORMAT,    /* it downloaded and parsed to nothing */
    VENDOR_ERR_MEMORY,
    VENDOR_ERR_SPACE,
    VENDOR_ERR_WRITE,
} vendor_err_t;

typedef struct {
    vendor_state_t state;
    vendor_err_t   err;
    int            pct;            /* 0..100 over the whole job */
    uint32_t       bytes;          /* downloaded so far, this file */
    uint32_t       total;          /* what the server said, or 0 if it did not */
    uint32_t       rate_bps;       /* bytes a second, over the last second */
    int32_t        eta_s;          /* seconds left, or -1 when it cannot be said */
    uint32_t       oui_entries;
    uint32_t       company_entries;
} vendor_job_t;

/* What is on the device now. `when` is 0 when the tables were installed by the
 * old procedure or before the clock was set -- present but undated, which the
 * screen has to be able to say. */
typedef struct {
    bool     present;
    time_t   when;
    uint32_t oui_entries;
    uint32_t company_entries;
    uint32_t bytes;
} vendor_installed_t;

void svc_vendor_init(void);

/* Start an update. False when one is already running, or when there is no
 * network -- and in the second case the job's error says so, so the screen can
 * explain rather than just refuse. */
bool svc_vendor_update(void);

/* Ask it to stop. It finishes the chunk it is on and unwinds; the tables that
 * were already there are untouched until both new ones are built. */
void svc_vendor_cancel(void);

void svc_vendor_job(vendor_job_t *out);
bool svc_vendor_busy(void);

/* Both tables and the record of when they arrived. False if nothing was there.
 * Refuses while an update is running, because deleting the files under it is
 * not something a person can have meant. */
bool svc_vendor_delete(void);

void svc_vendor_installed(vendor_installed_t *out);

#ifdef __cplusplus
}
#endif
