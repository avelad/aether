/*
 * An LR2021 for the Cell Scanner's tests, in virtual time: bursts of the air
 * the test makes up, lost when nobody reads them in time. Included once, after
 * cl_g_air.c, whose insides it checks against.
 */
#pragma once

#include <assert.h>
#include <string.h>

/* The test's: random numbers, and what is on the air. */
static int any(int n);
static void air_read(uint32_t khz, int64_t at, int8_t *iq, size_t pairs);
static float air_dbm(uint32_t khz);

static int64_t s_us;       /* the P4's clock */
static int64_t s_done;     /* the stream's samples handed over or lost */
static int64_t s_origin;   /* when the stream started, samples */
static uint32_t s_freq, s_tick0;
static bool s_open, s_told;
static int s_deaf, s_restart_in = -1;
struct os_rf_session {
    int unused;
};
static struct os_rf_session s_fake;

int64_t esp_timer_get_time(void)
{
    return s_us;
}
int os_rf_count(void)
{
    return 1;
}
bool os_rf_info(int i, os_rf_info_t *f)
{
    f->chip = OS_RF_CHIP_LR2021;
    f->modes = OS_RF_IQ;
    f->iq_rate_count = 1;
    f->iq_rate_hz[0] = CL_G_RATE;
    f->iq_samples_max = 65536;
    return i == 0;
}
static void start(void)
{
    s_origin = s_us / 4;
    s_done = 0;
    s_told = false;
    s_tick0 = (uint32_t)any(1 << 30) * 4;
}
os_rf_err_t os_rf_open(int i, const os_rf_cfg_t *c, os_rf_session_t **out)
{
    assert(i == 0 && !s_open && c->iq_samples == BURST && c->iq_period_ticks == 4 * BURST);
    s_open = true;
    s_freq = c->freq_hz;
    start();
    *out = &s_fake;
    return OS_RF_OK;
}
void os_rf_close(os_rf_session_t *s)
{
    assert(!s || s_open);
    s_open = s ? false : s_open;
}
os_rf_err_t os_rf_tune(os_rf_session_t *s, uint32_t hz)
{
    assert(s && s_open);
    s_freq = hz;
    start();
    return OS_RF_OK;
}
bool os_rf_read(os_rf_session_t *s, os_rf_rec_t *r, void *buf, size_t size, uint32_t ms)
{
    assert(s == &s_fake && s_open && size >= 4 * BURST);
    r->freq_hz = s_freq;
    r->rssi_x2 = INT16_MIN;
    if (s_deaf) {
        s_deaf--;
        r->type = OS_RF_REC_STOPPED;
        return true;
    }
    if (!s_told) {
        s_told = true;
        r->type = OS_RF_REC_STARTED;
        return true;
    }
    if (s_restart_in == 0) {
        s_restart_in = -1;
        start();
        return os_rf_read(s, r, buf, size, ms);
    }
    /* What nobody read in time is gone. */
    while ((s_origin + s_done + (int64_t)(HOLD + 1) * BURST) * 4 < s_us) {
        s_done += BURST;
    }
    const int64_t ready = (s_origin + s_done + BURST) * 4;
    if (ready > s_us + ms * 1000LL) {
        s_us += ms * 1000LL;
        return false;
    }
    s_us = ready > s_us ? ready : s_us;
    s_restart_in -= s_restart_in > 0;
    static int8_t iq[2 * BURST];
    memset(iq, 0, sizeof iq);
    air_read(s_freq / 1000, s_origin + s_done, iq, BURST);
    for (int i = 0; i < 2 * BURST; i++) {
        ((int16_t *)buf)[i] = (int16_t)(4 * iq[i] + 12); /* a DC, as the chip's */
    }
    r->type = OS_RF_REC_IQ;
    r->bytes = 4 * BURST;
    r->iq_t = s_tick0 + (uint32_t)(4 * s_done);
    r->rssi_x2 = (int16_t)(2 * air_dbm(s_freq / 1000));
    s_done += BURST;
    return true;
}
