/* os_rf_iq.h: see there. */
#include "os_rf_iq.h"

#include <string.h>

#include "os_rf_check.h"

void os_rf_iq_info(const os_rf_iq_view_t *views, int n, os_rf_info_t *out)
{
    memset(out, 0, sizeof *out);
    out->size = sizeof *out;
    out->chip = OS_RF_CHIP_C6;
    out->name = "ESP32-C6";
    out->modes = OS_RF_IQ;
    out->band_count = 1;
    out->bands[0].lo_hz = OS_RF_IQ_MIN_HZ;
    out->bands[0].hi_hz = OS_RF_IQ_MAX_HZ;
    out->os_chip = -1;
    for (int i = 0; i < n && i < OS_RF_IQ_RATES_MAX; i++) {
        out->iq_rate_hz[i] = views[i].rate_hz;
        out->iq_flat_hz[i] = views[i].flat_hz;
        out->iq_rate_count++;
    }
    out->iq_samples_max = RID_LINK_SDR_SAMPLES_LONG;
    out->iq_samples_quick = RID_LINK_SDR_SAMPLES_MAX;
    out->iq_gain_max = OS_RF_IQ_GAIN_MAX;
    out->iq_clock_hz = RID_LINK_SDR_CLOCK_HZ;
}

bool os_rf_iq_freq_ok(uint32_t hz)
{
    return hz >= OS_RF_IQ_MIN_HZ && hz <= OS_RF_IQ_MAX_HZ;
}

os_rf_err_t os_rf_iq_check(const os_rf_iq_view_t *views, int n, const os_rf_cfg_t *cfg, os_rf_iq_plan_t *out)
{
    memset(out, 0, sizeof *out);
    if (cfg->mode != OS_RF_IQ) {
        return OS_RF_E_MODE;
    }
    if (!os_rf_iq_freq_ok(cfg->freq_hz)) {
        return OS_RF_E_FREQ;
    }
    const os_rf_iq_view_t *v = NULL;
    for (int i = 0; i < n; i++) {
        if (views[i].rate_hz == cfg->iq_rate_hz) {
            v = &views[i];
        }
    }
    if (v == NULL) {
        return OS_RF_E_RATE;
    }
    if (cfg->iq_gain > OS_RF_IQ_GAIN_MAX) {
        return OS_RF_E_GAIN;
    }
    if (cfg->iq_samples == 0 || cfg->iq_samples > RID_LINK_SDR_SAMPLES_LONG) {
        return OS_RF_E_SAMPLES;
    }
    if (cfg->ring_bytes && (cfg->ring_bytes < OS_RF_RING_MIN || cfg->ring_bytes > OS_RF_RING_MAX)) {
        return OS_RF_E_ARG;
    }
    out->slot_bytes = cfg->iq_samples * 4u;
    uint32_t ring = cfg->ring_bytes;
    if (ring == 0) {
        ring = 4u * out->slot_bytes;
        ring = ring < OS_RF_RING_DEFAULT ? OS_RF_RING_DEFAULT : ring;
        ring = ring > OS_RF_RING_MAX ? OS_RF_RING_MAX : ring;
    }
    out->slots = ring / out->slot_bytes;
    if (out->slots == 0) {
        return OS_RF_E_SAMPLES;
    }
    if (out->slots > OS_RF_IQ_SLOTS_MAX) {
        out->slots = OS_RF_IQ_SLOTS_MAX;
    }
    out->req = (rid_link_sdr_req_t){
        .centre_khz = (cfg->freq_hz + 500u) / 1000u,
        .rate = v->rate,
        .filter = v->filter,
        .gain = cfg->iq_gain == OS_RF_IQ_GAIN_AGC ? RID_LINK_SDR_GAIN_AGC : cfg->iq_gain,
        .n = (uint16_t)cfg->iq_samples,
    };
    out->long_bursts = cfg->iq_samples > RID_LINK_SDR_SAMPLES_MAX;
    out->period = cfg->iq_period_ticks;
    out->rate_hz = v->rate_hz;
    return OS_RF_OK;
}
