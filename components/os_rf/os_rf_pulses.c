/* os_rf_pulses.h: see there. */
#include "os_rf_pulses.h"

#include <string.h>

static uint32_t mag(int32_t run)
{
    return run < 0 ? (uint32_t)(-(int64_t)run) : (uint32_t)run;
}

/* A run of `us` at the sign of `like`, kept inside int32. */
static int32_t with_sign(int32_t like, uint64_t us)
{
    if (us > INT32_MAX) {
        us = INT32_MAX;
    }
    return like < 0 ? -(int32_t)us : (int32_t)us;
}

void os_rf_pulses_init(os_rf_pulses_t *p, uint32_t gap_us, uint32_t squelch_db, uint32_t min_us,
    uint32_t max_runs, int32_t *buf, os_rf_pulses_emit emit, void *ctx)
{
    memset(p, 0, sizeof *p);
    p->gap_us = gap_us ? gap_us : OS_RF_PULSES_GAP_DEFAULT;
    p->squelch_db = (float)(squelch_db ? squelch_db : OS_RF_PULSES_SQUELCH_DEFAULT);
    p->min_us = min_us;
    p->max_runs = max_runs ? max_runs : OS_RF_PULSES_MAX_DEFAULT;
    p->buf = buf;
    p->emit = emit;
    p->ctx = ctx;
}

static void emit(os_rf_pulses_t *p, bool more)
{
    if (p->n) {
        p->emit(p->buf, p->n, more, p->peak, p->noise, p->t_first, p->ctx);
    }
    p->n = 0;
}

static void append(os_rf_pulses_t *p, int32_t run, int64_t now_us)
{
    if (p->n == 0 && !p->t_first) {
        p->t_first = now_us;
    }
    p->buf[p->n++] = run;
    if (p->n == p->max_runs) {
        emit(p, true);
    }
}

static void close_burst(os_rf_pulses_t *p)
{
    emit(p, false);
    p->open = false;
    p->quiet_us = 0;
    p->t_first = 0;
}

static void learn_floor(os_rf_pulses_t *p, float rssi, int64_t now_us)
{
    if (rssi <= OS_RF_PULSES_NO_RSSI) {
        return;
    }
    if (!p->floor_set || rssi < p->floor) {
        p->floor = rssi;
        p->floor_set = true;
    } else if (now_us > p->floor_us) {
        const float rise = OS_RF_PULSES_RISE_DB_S * (float)(now_us - p->floor_us) / 1e6f;
        p->floor = rssi - p->floor < rise ? rssi : p->floor + rise;
    }
    p->floor_us = now_us;
}

/* A whole run, after merging: the squelch and the burst. */
static void take(os_rf_pulses_t *p, int32_t run, float rssi, int64_t now_us)
{
    const bool loud = p->floor_set && rssi > OS_RF_PULSES_NO_RSSI && rssi >= p->floor + p->squelch_db;
    if (!p->open) {
        if (!loud) {
            learn_floor(p, rssi, now_us);
            if (run < 0 && mag(run) >= p->gap_us) {
                /* Silence: what came before it is not part of the next burst. */
                p->pre_count = 0;
                return;
            }
            p->pre[p->pre_head] = run;
            p->pre_head = (p->pre_head + 1u) % OS_RF_PULSES_PRE;
            if (p->pre_count < OS_RF_PULSES_PRE) {
                p->pre_count++;
            }
            return;
        }
        p->open = true;
        p->peak = rssi;
        p->noise = p->floor;
        p->quiet_us = 0;
        p->t_first = 0;
        /* The pre-trigger, oldest first, minus a leading quiet: the silence
         * before a burst is not part of it. */
        uint32_t i = (p->pre_head + OS_RF_PULSES_PRE - p->pre_count) % OS_RF_PULSES_PRE;
        bool lead = true;
        for (uint32_t k = 0; k < p->pre_count; k++, i = (i + 1u) % OS_RF_PULSES_PRE) {
            const int32_t r = p->pre[i];
            if (lead && r < 0 && mag(r) >= p->gap_us) {
                continue;
            }
            lead = false;
            append(p, r, now_us);
        }
        p->pre_count = 0;
    }
    if (rssi > p->peak) {
        p->peak = rssi;
    }
    if (run < 0 && mag(run) >= p->gap_us) {
        append(p, -(int32_t)p->gap_us, now_us);
        close_burst(p);
        return;
    }
    append(p, run, now_us);
    if (loud) {
        p->quiet_us = 0;
    } else {
        p->quiet_us += mag(run);
        if (p->quiet_us >= p->gap_us) {
            close_burst(p);
        }
    }
}

void os_rf_pulses_feed(os_rf_pulses_t *p, int32_t run, float rssi, int64_t now_us)
{
    if (run == 0) {
        return;
    }
    p->last_us = now_us;
    if (p->pend && p->pend_taken) {
        /* The quiet already went out whole; more of it adds nothing. */
        if (run < 0) {
            return;
        }
        p->pend_taken = false;
        p->pend_run = run;
    } else if (!p->pend) {
        p->pend = true;
        p->pend_run = run;
    } else if ((run < 0) == (p->pend_run < 0) || (p->min_us && mag(run) < p->min_us)) {
        /* One level, or a glitch: it belongs to the run before it. */
        p->pend_run = with_sign(p->pend_run, (uint64_t)mag(p->pend_run) + mag(run));
    } else {
        const int32_t whole = p->pend_run;
        p->pend_run = run;
        take(p, whole, rssi, now_us);
    }
    /* A quiet as long as the gap can only grow: it closes the burst now,
     * not when the next run arrives. */
    if (p->pend && !p->pend_taken && p->pend_run < 0 && mag(p->pend_run) >= p->gap_us) {
        p->pend_taken = true;
        take(p, p->pend_run, rssi, now_us);
    }
}

void os_rf_pulses_tick(os_rf_pulses_t *p, int64_t now_us)
{
    if (!p->open || !p->last_us || now_us - p->last_us < (int64_t)p->gap_us) {
        return;
    }
    os_rf_pulses_flush(p);
}

void os_rf_pulses_flush(os_rf_pulses_t *p)
{
    if (p->open && p->pend && !p->pend_taken) {
        const int32_t r = p->pend_run;
        append(p, r < 0 && mag(r) > p->gap_us ? -(int32_t)p->gap_us : r, p->last_us);
    }
    p->pend = false;
    p->pend_taken = false;
    if (p->open) {
        close_burst(p);
    }
    p->pre_count = 0;
}
