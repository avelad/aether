/*
 * What os_rf says about the co-processor's receiver and whether an IQ request
 * fits it -- private to os_rf, plain C, tested on the host
 * (test/host/test_os_rf.c). The views are svc_sdr's (ESPECTRO §10.2), passed
 * in so this file needs nothing of the firmware's.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "os_rf.h"
#include "rid_link.h"

typedef struct {
    uint32_t rate_hz;
    uint32_t flat_hz;
    uint8_t rate;   /* rid_link_sdr_rate_t */
    uint8_t filter; /* capacitor code, or RID_LINK_SDR_FILTER_CAL */
} os_rf_iq_view_t;

/* ESPECTRO §10.1: what arrives at all. */
#define OS_RF_IQ_MIN_HZ 1850000000u
#define OS_RF_IQ_MAX_HZ 2700000000u
/* ESPECTRO §10.3: the highest calibrated gain index on V1. */
#define OS_RF_IQ_GAIN_MAX 79u

/* Bursts a session holds for the app at most, whatever the ring's size: many
 * tiny bursts would only make the queue of their headers large. */
#define OS_RF_IQ_SLOTS_MAX 256u

/* A session as the task runs it. */
typedef struct {
    rid_link_sdr_req_t req;  /* centre, rate, filter, gain, n: every burst's */
    bool long_bursts;        /* more than RID_LINK_SDR_SAMPLES_MAX: the long mode */
    uint32_t period;         /* ticks; 0 = back to back */
    uint32_t rate_hz;
    uint32_t slot_bytes;     /* one burst's samples */
    uint32_t slots;          /* bursts the session holds for the app */
} os_rf_iq_plan_t;

/* The whole os_rf_info_t for the co-processor, `views` fastest first. */
void os_rf_iq_info(const os_rf_iq_view_t *views, int n, os_rf_info_t *out);
/* The frequency, to the kHz, if it is one the receiver brings in. */
bool os_rf_iq_freq_ok(uint32_t hz);
/* Checks a whole cfg (an app's, zero-extended to this API's size); on OK fills
 * the plan. */
os_rf_err_t os_rf_iq_check(const os_rf_iq_view_t *views, int n, const os_rf_cfg_t *cfg, os_rf_iq_plan_t *out);
