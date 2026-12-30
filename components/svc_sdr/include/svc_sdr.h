/*
 * svc_sdr -- a sweep from the co-processor's own receiver (ESPECTRO §10).
 *
 * The C6 copies bursts of raw baseband into its SRAM (coproc/firmware/main/
 * sdr.c); this service takes the link, asks for one burst per hop across the
 * steps it is given, turns each into a spectrum and folds it onto the steps
 * the way the other radios' sweeps are folded. The contract is theirs --
 * start, read a snapshot, read rows, stop -- so Espectro draws it with the
 * same code. The difference is the unit: dBFS, not dBm (sdr_dsp.h).
 *
 * WHILE IT RUNS THE CO-PROCESSOR DOES NOTHING ELSE: no Remote ID, no
 * Bluetooth scan, no Wi-Fi station (COPROCESSOR §14). So it does not start
 * while the station is on -- the user's network is not taken away by a
 * screen -- and the receiver gets the link back when it stops.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "board.h"
#include "rid_link.h"

#ifdef __cplusplus
extern "C" {
#endif

/* THE VIEWS. What one burst shows well (ESPECTRO §10.2 for the C6, §10.6 for
 * the C5): the rate, the filter's capacitor code that keeps what is outside
 * from folding in, and how far either side of the centre the result is flat. */
typedef enum {
    SVC_SDR_VIEW_40 = 0,   /* 80 MS/s: ±18 MHz used of ±40 */
    SVC_SDR_VIEW_20,       /* 40 MS/s: ±10 of ±20 */
    SVC_SDR_VIEW_10,       /* 16 MS/s on the C6, 20 on the C5: ±5 */
    SVC_SDR_VIEW_COUNT
} svc_sdr_view_t;

/* THE BOARD'S CO-PROCESSOR: V1's C6, or the C5 of V2 and the AIR. In kHz: 5 GHz
 * does not fit 32 bits of Hz. */
#define SVC_SDR_BANDS_MAX 2
typedef struct {
    const char *name;       /* "ESP32-C6" */
    const char *tag;        /* "C6", for a status line */
    bool c5;
    uint8_t gain;           /* the sweep's fixed gain index (ESPECTRO §10.3, §10.6) */
    uint8_t gain_max;       /* the highest calibrated one */
    uint16_t samples_quick; /* a burst up to this needs no restart; 0: every one does */
    /* What the receiver brings in, ascending (ESPECTRO §10.1, §10.6). */
    uint8_t band_count;
    struct {
        uint32_t lo_khz, hi_khz;
    } band[SVC_SDR_BANDS_MAX];
} svc_sdr_chip_t;
const svc_sdr_chip_t *svc_sdr_chip(void);

typedef enum {
    SVC_SDR_OFF = 0,
    SVC_SDR_STARTING,  /* taking the link, the co-processor changing mode */
    SVC_SDR_RUNNING,
    SVC_SDR_NO_WIFI,   /* refused: the Wi-Fi station holds the co-processor */
    SVC_SDR_NO_CHIP,   /* the co-processor did not enter the mode: an old image */
    SVC_SDR_FAILED,    /* the link did not answer */
} svc_sdr_state_t;

/* Where the source exists at all: a co-processor that can capture. */
bool svc_sdr_supported(void);

/* `khz` ascending, at most BOARD_SPECTRUM_STEPS_MAX, inside one of the chip's
 * bands: false if they are not. `gain` is a receiver gain index, or 0xFF for the AGC. Returns
 * at once; the state says how it went. Restarting with new steps is a stop and
 * a start. */
bool svc_sdr_start(const uint32_t *khz, uint16_t n, svc_sdr_view_t view, uint8_t gain, uint8_t row_sweeps);
void svc_sdr_stop(void);
svc_sdr_state_t svc_sdr_state(void);
bool svc_sdr_running(void);

/* As board_lora_spectrum_read() / _rows(), in dBFS. */
bool svc_sdr_read(board_spectrum_snapshot_t *out, uint16_t win_rows);
size_t svc_sdr_rows(int8_t *dst, size_t max_rows);

/* What a view is, for os_rf's IQ sessions: the rate, the rid_link rate and
 * filter codes, and how far either side of the centre it is flat. */
typedef struct {
    uint32_t rate_hz;
    uint32_t flat_hz;
    uint8_t rate;     /* rid_link_sdr_rate_t */
    uint8_t filter;   /* capacitor code, or RID_LINK_SDR_FILTER_CAL */
} svc_sdr_view_info_t;
bool svc_sdr_view_info(svc_sdr_view_t view, svc_sdr_view_info_t *out);

/* --- RAW BURSTS ----------------------------------------------------------------
 *
 * For os_rf's IQ sessions (os_rf.h): the bursts themselves, not a sweep. One
 * holder at a time, and never while the sweep runs: claim() is quick and says
 * whether it may go on (false: the sweep, another holder, or the Wi-Fi
 * station); enter() takes the link and the mode, slowly, from the holder's own
 * task -- with `long_bursts` it power-cycles the co-processor first, for bursts
 * of more than RID_LINK_SDR_SAMPLES_MAX (rid_link.h, the long mode); release()
 * hands everything back, and the sweep may start again. */
bool svc_sdr_iq_claim(void);
/* SVC_SDR_RUNNING, or why not. */
svc_sdr_state_t svc_sdr_iq_enter(bool long_bursts);
/* As coproc_sdr_capture(): a timed burst not taken is true with cap->n 0. */
bool svc_sdr_iq_burst(const rid_link_sdr_req_t *req, rid_link_sdr_cap_t *cap, int16_t *iq);
/* Features the co-processor said it has (RID_LINK_FEAT_*), read by enter(). */
uint8_t svc_sdr_iq_features(void);
void svc_sdr_iq_release(void);

/* The last burst's AGC gain span and clipped samples, for the status line. */
typedef struct {
    uint8_t gain_min, gain_max;
    uint16_t clipped;
    uint16_t hops;   /* bursts one sweep takes */
} svc_sdr_info_t;
void svc_sdr_info(svc_sdr_info_t *out);

#ifdef __cplusplus
}
#endif
