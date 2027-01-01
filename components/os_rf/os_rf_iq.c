/* os_rf_iq.h: see there. */
#include "os_rf_iq.h"

#include <string.h>

#include "os_rf_check.h"

void os_rf_iq_info(const os_rf_iq_radio_t *r, os_rf_info_t *out)
{
    memset(out, 0, sizeof *out);
    out->size = sizeof *out;
    out->chip = r->chip;
    out->name = r->name;
    out->modes = OS_RF_IQ;
    out->band_count = 1;
    out->bands[0].lo_hz = r->lo_hz;
    out->bands[0].hi_hz = r->hi_hz;
    out->os_chip = -1;
    for (int i = 0; i < r->n && i < OS_RF_IQ_RATES_MAX; i++) {
        out->iq_rate_hz[i] = r->view[i].rate_hz;
        out->iq_flat_hz[i] = r->view[i].flat_hz;
        out->iq_rate_count++;
    }
    out->iq_samples_max = RID_LINK_SDR_SAMPLES_LONG;
    out->iq_samples_quick = r->samples_quick;
    out->iq_gain_max = r->gain_max;
    out->iq_clock_hz = RID_LINK_SDR_CLOCK_HZ;
}

bool os_rf_iq_freq_ok(const os_rf_iq_radio_t *r, uint32_t hz)
{
    return hz >= r->lo_hz && hz <= r->hi_hz;
}

os_rf_err_t os_rf_iq_check(const os_rf_iq_radio_t *r, const os_rf_cfg_t *cfg, os_rf_iq_plan_t *out)
{
    memset(out, 0, sizeof *out);
    if (cfg->mode != OS_RF_IQ) {
        return OS_RF_E_MODE;
    }
    if (!os_rf_iq_freq_ok(r, cfg->freq_hz)) {
        return OS_RF_E_FREQ;
    }
    const os_rf_iq_view_t *v = NULL;
    for (int i = 0; i < r->n; i++) {
        if (r->view[i].rate_hz == cfg->iq_rate_hz) {
            v = &r->view[i];
        }
    }
    if (v == NULL) {
        return OS_RF_E_RATE;
    }
    if (cfg->iq_gain > r->gain_max) {
        return OS_RF_E_GAIN;
    }
    if (cfg->iq_samples == 0 || cfg->iq_samples > RID_LINK_SDR_SAMPLES_LONG) {
        return OS_RF_E_SAMPLES;
    }
    out->slot_bytes = cfg->iq_samples * 4u;
    const os_rf_err_t e = os_rf_iq_slots(cfg, &out->slots);
    if (e != OS_RF_OK) {
        return e;
    }
    out->req = (rid_link_sdr_req_t){
        .centre_khz = (cfg->freq_hz + 500u) / 1000u,
        .rate = v->rate,
        .filter = v->filter,
        .gain = cfg->iq_gain == OS_RF_IQ_GAIN_AGC ? RID_LINK_SDR_GAIN_AGC : cfg->iq_gain,
        .n = (uint16_t)cfg->iq_samples,
    };
    out->long_bursts = cfg->iq_samples > r->samples_quick;
    out->period = cfg->iq_period_ticks;
    out->rate_hz = v->rate_hz;
    return OS_RF_OK;
}
