/*
 * The app's receiver: one task that takes I/Q bursts from the co-processor for
 * 4G and 5G and from the LR2021 for 2G and NB-IoT (os_rf.h) and turns them into
 * cells. It searches the bands, reads what a cell broadcasts, follows its
 * signal, and measures the spectrum. It never transmits, and it does not read
 * paging, which carries subscribers' temporary identities.
 *
 * Requests return at once and replace the one before; the screens copy the
 * state out when cl_air_gen() moves.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "cl_gsm.h"
#include "cl_rrc.h"

#define CL_CELLS_MAX  64
#define CL_HISTORY    60
#define CL_LEVEL_NONE (-100.0f)

typedef struct {
    bool nr;
    bool gsm;          /* 2G */
    bool iot;          /* NB-IoT; none of the three: 4G */
    bool weak;         /* the last try to read it fell short of signal */
    bool old;          /* from a search before the last, which did not look for its kind */
    bool unread;       /* 5G: a set-up this reader does not take */
    uint16_t pci;      /* 2G: its BSIC */
    uint32_t khz;      /* 2G: its beacon's; 4G, NB-IoT: its centre; 5G: its synchronisation block's */
    uint8_t nrb;       /* 4G: its width, resource blocks; 0 until its MIB is read */
    uint8_t ports, ng;
    uint8_t place;     /* NB-IoT: cl_nb_place_t */
    int64_t seen;      /* when it was last received, or 0 with the clock not set */
    float level;       /* dB, relative: the receiver's gain is fixed, not calibrated */
    /* 5G, from its MIB */
    uint8_t kssb, coreset, search, dmrs, ssb, half;
    /* 2G: channel numbers */
    uint8_t own_count, near_count;
    uint16_t own[CL_G_OWN];   /* those it uses, once it has said so */
    uint16_t near[CL_G_NEAR]; /* its neighbours' beacons */
    bool complete;     /* every message of interest has been read */
    cl_info_t info;
} cl_cell_t;

/* 2, 4, 5 or CL_IOT */
int cl_tech(const cl_cell_t *c);
/* Whether the LR2021 is what receives it: the Wi-Fi does not stop that. */
static inline bool cl_by_lora(const cl_cell_t *c)
{
    return c->gsm || c->iot;
}
/* The centre and width of what it occupies; false while not known. A 2G
 * cell's channels are not together: its beacon. */
bool cl_cell_span(const cl_cell_t *c, uint32_t *centre_khz, uint32_t *width_khz);

typedef enum {
    CL_IDLE,
    CL_SCAN,
    CL_READ,
    CL_WATCH,
    CL_SPECTRUM
} cl_job_t;
typedef enum {
    CL_OK,
    CL_NO_RADIO,
    CL_WIFI_ON,
    CL_RADIO_FAILED,
    CL_NO_MEMORY
} cl_err_t;

/* The parts of the spectrum the receivers reach where phones are answered: the
 * co-processor's, and last the LR2021's, whose steps are its channels. */
#define CL_BANDS    6
#define CL_BAND_2G  4 /* the first of the LR2021's */
#define CL_BAND_IOT 5
#define CL_SPEC_KHZ 250
#define CL_G_KHZ    200
#define CL_N_KHZ    100
#define CL_SPEC_MAX 360
typedef struct {
    uint16_t name; /* MHz, as people call it */
    uint32_t lo_khz, hi_khz;
} cl_band_t;
extern const cl_band_t CL_BAND[CL_BANDS];
int cl_band_step(int band); /* kHz from a point of its spectrum to the next */

typedef struct {
    cl_job_t job;
    cl_err_t err;
    int cell;            /* READ and WATCH: which */
    int step, steps;     /* SCAN: windows, then cells; READ: messages */
    bool naming;         /* SCAN: its second half, asking each cell who it is */
    bool all;            /* READ: one of all of them */
    int all_done, all_count;
    int64_t since_us;    /* when this cell's reading, or the scan, began */
    bool has_2g, has_4g; /* 2G and NB-IoT, 4G and 5G: the radios this board has: the LR2021, the co-processor */
    bool scanned;        /* a search has ended, now or before the app opened */
    int count;
    cl_cell_t cells[CL_CELLS_MAX];
    float history[CL_HISTORY]; /* WATCH: a level each second, the latest last */
    int history_count;
    bool spec_ok[CL_BANDS];
    float spec[CL_BANDS][CL_SPEC_MAX]; /* dB, from lo_khz up */
} cl_state_t;

/* What a search looks for. */
#define CL_WANT_2G   1u
#define CL_WANT_IOT  2u
#define CL_WANT_WIDE 4u /* 4G and 5G: the same bands, in one pass */

/* Loads the last search and starts the task. */
bool cl_air_start(void);
void cl_air_stop(void);

/* What of `want` this board receives, or all it does when it is none. The cells
 * of the other kinds stay in the list, as old. */
void cl_air_scan(unsigned want);
/* What the Wi-Fi did not let end (CL_WIFI_ON), once it is off. */
void cl_air_resume(void);
/* Reads a cell if it has not been, or again, then follows its signal. */
void cl_air_open(int cell, bool again);
void cl_air_read_all(void);
void cl_air_spectrum(int band);
void cl_air_idle(void);

uint32_t cl_air_gen(void);
void cl_air_copy(cl_state_t *out);
