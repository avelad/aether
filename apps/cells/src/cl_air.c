/*
 * The receiver's task (cl_air.h).
 *
 * Everything is timed on the co-processor's clock, 16 ticks a microsecond:
 * once a burst shows where a cell's frames start, the bursts after it are
 * asked for at the subframes that carry what is wanted (os_rf_iq_at). The
 * next burst is asked for before the last one is worked on, so the readout
 * and the arithmetic overlap.
 */
#include "cl_air.h"

#include <math.h>
#include <string.h>

#include "cl_dsp.h"
#include "cl_g_air.h"
#include "cl_lte.h"
#include "cl_n_air.h"
#include "cl_nr.h"
#include "cl_sync.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "os_appdata.h"
#include "os_rf.h"
#include "os_time.h"

#define GAIN     60         /* the receiver's gain index: fixed, so levels compare */
#define MS       16000u     /* ticks */
#define FRAME    (10 * MS)
#define CYCLE    (1024 * FRAME) /* the frame numbers' */
#define SLOTS    3 /* bursts a session holds: those nobody asked for fill it between two that were */
#define LEAD     150 /* ticks before a subframe its burst starts */
#define DELAY    48 /* from the trigger to the first sample */
#define PSS_LTE  6933 /* a subframe's start to its primary signal's useful part */
#define PSS_STEP 12000 /* ticks: a burst holds this much more than the signals it looks for */
#define OPENS    3 /* the co-processor restarts for a session, and now and then does not answer */
/* The soonest a burst can be asked for. The co-processor may be handing over
 * two others first: at 80 ms one in six is too late, at 110 one in two hundred, and
 * each costs a third of a second. */
#define AHEAD (110 * MS)

const cl_band_t CL_BAND[CL_BANDS] = {
    {1800, 1850000, 1880000}, {1900, 1930000, 2000000}, {2100, 2110000, 2200000}, {2600, 2620000, 2690000},
    {900, 925000, 960000}, {800, 791000, 821000}};
#define WIDE_BANDS CL_BAND_2G /* the co-processor's */

typedef struct {
    cl_job_t job;
    int arg;
    bool again;
} request_t;

static SemaphoreHandle_t s_lock, s_done, s_work, s_worked; /* the last two: cl_sync's second lane */
static volatile uint32_t s_gen, s_seq;
static volatile bool s_stop, s_running;
static request_t s_req;
static cl_state_t s_st;
static uint32_t s_mine; /* the request being served */
static float s_ppm; /* the two clocks' difference: the co-processor's crystal */
static bool s_ppm_known;
#define PPMS 9
static float s_ppms[PPMS];
static int s_ppm_n;

static struct {
    os_rf_session_t *s;
    int index, msps;
    int stopped; /* why the last session ended by itself */
    uint32_t khz;
    uint32_t last; /* the last burst's tick */
    uint32_t ref;  /* a tick, and when the P4 has a burst taken then (clock_read) */
    int64_t ref_us;
    bool ref_set;
    uint32_t epoch; /* where the frame numbers' cycle starts */
    uint32_t want;
    int32_t off; /* the burst asked for, from the epoch */
    int per;
} s_air = {.index = -1};

static int16_t s_iq[2 * CL_BURST];
static uint8_t s_out[CL_OUT_MAX];
static cl_msg_t s_msg;
static cl_lte_t s_lte;
static cl_info_t s_info;

/* ---- state ---- */

static void hold(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
}
static void release(bool changed)
{
    xSemaphoreGive(s_lock);
    if (changed) {
        s_gen++;
    }
}
static bool gone(void)
{
    return s_stop || s_seq != s_mine;
}
static void step(int n, int of)
{
    hold();
    s_st.step = n;
    s_st.steps = of;
    release(true);
}
static bool fail(cl_err_t e)
{
    hold();
    s_st.err = e;
    release(true);
    return false;
}

/* Who has the co-processor's radio: the network, or something else of the
 * system's that is passing. */
static cl_err_t taken(void)
{
    return os_rf_wifi_on() ? CL_WIFI_ON : CL_RADIO_FAILED;
}

/* ---- bursts ---- */

static void radio_off(void)
{
    os_rf_close(s_air.s);
    s_air.s = NULL;
}

/* Every burst reads the co-processor's clock, late by its way over the link.
 * Now and then that takes 100 ms more, and a request reckoned from such a
 * burst is for a time gone: only an earlier arrival moves the reckoning at once. */
static void clock_read(uint32_t tick, int64_t us)
{
    const int32_t past = (int32_t)(tick - s_air.ref);
    const int64_t due = s_air.ref_us + past / 16;
    const int64_t late = us - due;
    s_air.ref_us = !s_air.ref_set ? us : due + (late < 100 ? late : 100);
    s_air.ref = tick;
    s_air.ref_set = true;
}

/* The next burst in time for `until`, or false: none, or the session ended. */
static bool next(uint32_t want, bool any, int64_t until)
{
    while (!gone()) {
        const int64_t left = until - esp_timer_get_time();
        if (left <= 0) {
            return false;
        }
        os_rf_rec_t r = {.size = sizeof r};
        if (!os_rf_read(s_air.s, &r, s_iq, sizeof s_iq, left > 100000 ? 100 : (uint32_t)(left / 1000) + 1)) {
            continue;
        }
        if (r.type == OS_RF_REC_STOPPED) {
            radio_off();
            s_air.stopped = r.status;
            return false;
        }
        if (r.type != OS_RF_REC_IQ || r.bytes < CL_BURST * 4) {
            continue;
        }
        clock_read(r.iq_t, r.t_us);
        const int32_t d = (int32_t)(r.iq_t - want);
        if (any || (d > -200 && d < 200)) {
            s_air.last = r.iq_t;
            return true;
        }
    }
    return false;
}

static bool tune(uint32_t khz, int msps)
{
    cl_g_close(); /* one at a time: the P4 has no time for both */
    if (s_air.s && s_air.msps == msps) {
        if (khz != s_air.khz && os_rf_tune(s_air.s, khz * 1000) != OS_RF_OK) {
            return fail(CL_RADIO_FAILED);
        }
        s_air.khz = khz;
        return true;
    }
    radio_off();
    s_air.stopped = OS_RF_OK;
    if (s_air.index < 0) {
        for (int i = 0; i < os_rf_count(); i++) {
            os_rf_info_t f = {.size = sizeof f};
            if (os_rf_info(i, &f) && f.chip == OS_RF_CHIP_C6 && f.modes & OS_RF_IQ) {
                s_air.index = i;
            }
        }
        if (s_air.index < 0) {
            return fail(CL_NO_RADIO);
        }
    }
    const os_rf_cfg_t c = {.size = sizeof c,
        .mode = OS_RF_IQ,
        .freq_hz = khz * 1000,
        .iq_rate_hz = (uint32_t)msps * 1000000u,
        .iq_samples = CL_BURST,
        /* No period: on one, the session is busy waiting for its next burst
         * and an earlier one asked for is late. */
        .ring_bytes = SLOTS * CL_BURST * 4,
        .iq_gain = GAIN};
    for (int i = 0; i < OPENS && !gone(); i++) {
        const os_rf_err_t e = os_rf_open(s_air.index, &c, &s_air.s);
        if (e != OS_RF_OK) {
            s_air.s = NULL;
            if (e == OS_RF_E_BUSY) {
                return fail(taken());
            }
            return fail(e == OS_RF_E_NO_MEMORY ? CL_NO_MEMORY : CL_RADIO_FAILED);
        }
        /* The first burst says what the clock reads: it starts over with each session. */
        s_air.ref_set = false;
        if (next(0, true, esp_timer_get_time() + 12000000)) {
            s_air.msps = msps;
            s_air.khz = khz;
            s_air.epoch = s_air.last;
            return true;
        }
        if (s_air.stopped == OS_RF_E_BUSY) {
            return fail(taken());
        }
        radio_off();
    }
    return gone() ? false : fail(CL_RADIO_FAILED);
}

/* So many ticks of the cell's time on the co-processor's clock. */
static uint32_t stretched(int32_t ticks)
{
    return (uint32_t)(ticks + (int32_t)lrintf((float)ticks * -s_ppm * 1e-6f));
}

/* The soonest there is still time for: `off` ticks into the cycle, or any
 * whole number of `per` frames later. */
static uint32_t soonest(int32_t off, int per)
{
    while ((int32_t)(s_air.last - s_air.epoch) > (int32_t)CYCLE) {
        s_air.epoch += stretched(CYCLE);
    }
    const uint32_t now = s_air.ref + (uint32_t)((esp_timer_get_time() - s_air.ref_us) * 16);
    const int32_t every = per * (int32_t)FRAME;
    const uint32_t base = s_air.epoch + (uint32_t)off;
    const int32_t gap = (int32_t)(now + AHEAD - base);
    /* Floor division: the epoch may lie ahead. */
    const int32_t k = gap > 0 ? gap / every + 1 : -(-gap / every);
    return base + stretched(k * every);
}
/* Asks for that burst. */
static void aim(int32_t off, int per)
{
    s_air.off = off;
    s_air.per = per;
    if (s_air.s) {
        s_air.want = soonest(off, per);
        os_rf_iq_at(s_air.s, s_air.want);
    }
}
/* The burst aimed at. Aimed at before working on the last one, it arrives
 * meanwhile and is here already. One that got lost is asked for again. */
static bool fetch(void)
{
    for (int i = 0; i < 4 && s_air.s && !gone(); i++) {
        const int64_t due = s_air.ref_us + (int32_t)(s_air.want - s_air.ref) / 16;
        const int64_t now = esp_timer_get_time();
        if (next(s_air.want, false, (due > now ? due : now) + 250000)) {
            vTaskDelay(1);
            return true;
        }
        aim(s_air.off, s_air.per);
    }
    if (!gone()) {
        radio_off();
        fail(s_air.stopped == OS_RF_E_BUSY ? taken() : CL_RADIO_FAILED);
    }
    return false;
}
static bool burst(int32_t off, int per)
{
    aim(off, per);
    return fetch();
}
/* Where the subframe or slot meant to start at `at` does, seconds into the burst. */
static double start_of(uint32_t at)
{
    return ((int32_t)(at - s_air.last) - DELAY) / 16e6;
}
/* Moves the epoch by a share of how far off a burst's subframe was. */
static void follow(uint32_t at, double found, float share)
{
    const int32_t d = (int32_t)lrintf((float)((found - start_of(at)) * 16e6) * share);
    if (d > -80 && d < 80) {
        s_air.epoch += (uint32_t)d;
    }
}
/* The clocks' difference: the median of the last looks at clear cells. One
 * burst's own reading is off by up to 3 ppm, and following each one, or
 * trusting the first, leaves every later search and reading beside its cell. */
static void ppm_add(float ppm)
{
    s_ppms[s_ppm_n++ % PPMS] = ppm;
    float v[PPMS];
    const int n = s_ppm_n < PPMS ? s_ppm_n : PPMS;
    for (int i = 0; i < n; i++) {
        int j = i;
        for (; j && v[j - 1] > s_ppms[i]; j--) {
            v[j] = v[j - 1];
        }
        v[j] = s_ppms[i];
    }
    s_ppm = (v[n / 2] + v[(n - 1) / 2]) / 2;
    s_ppm_known = true;
}
static void clock_seen(const cl_hit_t *h, double hz, float base_ppm)
{
    if (h->pss >= 0.45f && h->sss >= 0.4f) {
        ppm_add(base_ppm + h->cfo / (float)(hz * 1e-6));
    }
}

/* ---- 4G ---- */

static int rate_of(const cl_cell_t *c)
{
    if (cl_by_lora(c)) {
        return 0;
    }
    return !c->nr && c->nrb > 50 ? 40 : 16;
}
/* Where a part's burst starts, from its subframe. */
static int32_t part_off(int msps, int part)
{
    return msps == 16 ? -LEAD : (int32_t)lrintf((float)(cl_lte_part_at[part] * 16e6));
}

/* Finds the cell's frames: the epoch becomes the start of a subframe 0. */
static bool lte_find(cl_cell_t *c, int msps)
{
    const uint32_t steps = msps == 40 ? 20 : 7;
    const uint32_t width = msps == 40 ? 4000 : PSS_STEP;
    const double off = s_ppm * 1e-3 * c->khz;
    cl_hit_t best = {0};
    float top = 0;
    uint32_t at = 0;
    aim(0, 1);
    for (uint32_t i = 0; i < 3 * steps; i++) {
        if (!fetch()) {
            return false;
        }
        const uint32_t t = s_air.last;
        aim((int32_t)((i + 1) % steps * width), 1);
        cl_hit_t h;
        const float v = cl_sync_find(s_iq, msps, off, false, c->pci, &h);
        if (v > top) {
            top = v;
            best = h;
            at = t;
        }
        if (top > 0.2f || (i % steps == steps - 1 && top > (i < steps ? 0.12f : 0.05f))) {
            break;
        }
    }
    if (top < 0.012f) {
        return false;
    }
    clock_seen(&best, c->khz * 1e3, s_ppm);
    hold();
    c->level = best.level;
    release(true);
    s_air.epoch =
        at + DELAY + (uint32_t)lrintf((float)(best.pos * 16 / msps)) - PSS_LTE + (best.half ? 5 * MS : 0);
    return true;
}

/* What a master block said: when its frame numbers start, and the cell. */
typedef struct {
    uint32_t epoch;
    int burst, nrb, ng, ports;
} mib_seen_t;

/* Whether another burst said the same as x. */
static bool mib_agrees(const mib_seen_t *was, int seen, const mib_seen_t *x)
{
    for (int k = 0; k < seen; k++) {
        /* The frame numbers start over every CYCLE. */
        int32_t d = (int32_t)(x->epoch - was[k].epoch) % (int32_t)CYCLE;
        d = d < 0 ? -d : d;
        if (was[k].burst != x->burst && (d < (int32_t)MS || d > (int32_t)(CYCLE - MS)) &&
            was[k].nrb == x->nrb && was[k].ng == x->ng && was[k].ports == x->ports) {
            return true;
        }
    }
    return false;
}

/* Its master block: the frame number, which sets the epoch, and its width. */
static bool lte_mib(cl_cell_t *c, int msps, int tries)
{
    static const uint8_t WIDTH[3] = {50, 25, 6};
    /* What each good checksum said: sixteen bits, tried in so many ways, pass
     * by chance now and then. Two bursts that agree, frame number included, do not. */
    mib_seen_t was[8];
    int seen = 0;
    const int part = msps == 40 ? 3 : 0;
    const uint32_t zero = s_air.epoch;
    for (int i = 0; i < tries; i++) {
        if (!burst(part_off(msps, part) + (int32_t)((uint32_t)(i & 3) * FRAME), 4)) {
            return false;
        }
        const uint32_t sf = s_air.want - (uint32_t)part_off(msps, part);
        for (int w = 0; w < (c->nrb ? 1 : 3); w++) {
            double found;
            float snr;
            s_lte = (cl_lte_t){.pci = c->pci,
                .nrb = c->nrb && c->nrb <= (msps == 40 ? 110 : 50) ? c->nrb : WIDTH[w],
                .ports = 4,
                .msps = msps,
                .fc = c->khz * 1e3,
                .ppm = s_ppm,
                .ppm0 = s_ppm};
            cl_lte_front(&s_lte, s_iq, CL_BURST, part, 0, start_of(sf), &found, &snr);
            for (int p = 4; p; p /= 2) {
                s_lte.ports = p;
                int nrb;
                int ng;
                int ports;
                const int sfn = cl_lte_mib(&s_lte, &nrb, &ng, &ports);
                if (sfn < 0) {
                    continue;
                }
                const uint32_t epoch = sf - stretched(sfn * (int32_t)FRAME);
                const mib_seen_t now = {epoch, i, nrb, ng, ports};
                if (!mib_agrees(was, seen, &now)) {
                    was[seen < 8 ? seen++ : 7] = now;
                    continue;
                }
                s_air.epoch = sf;
                follow(sf, found, 1);
                s_air.epoch -= stretched(sfn * (int32_t)FRAME);
                hold();
                c->nrb = (uint8_t)nrb;
                c->ports = (uint8_t)ports;
                c->ng = (uint8_t)ng;
                release(true);
                return true;
            }
        }
    }
    s_air.epoch = zero;
    return false;
}

/* One message: subframe y of the `span` from `first` on, every `per` frames.
 * `*hint` is where in its window the last one was found. */
static int lte_message(cl_cell_t *c, int first, int span, int per, int *hint)
{
    const bool sib1 = !hint;
    const int parts = s_air.msps == 40 ? 3 : 1;
    const int si_passes = span == 40 ? 2 : 3;
    const int passes = sib1 ? 14 : si_passes;
    cl_dci_t d;
    int hit = -1;
    int got = 0;
    double found;
    float snr;
    s_lte = (cl_lte_t){.pci = c->pci,
        .nrb = c->nrb,
        .ports = c->ports,
        .msps = s_air.msps,
        .ng = c->ng,
        .fc = c->khz * 1e3,
        .ppm = s_ppm,
        .ppm0 = s_ppm};
    memset(&s_msg, 0, sizeof s_msg);
    for (int i = 0; i < passes * span && hit < 0; i++) {
        const int y = ((hint ? *hint : 0) + i) % span;
        const int x = first + y;
        const int sf = x % 10;
        if (!sib1 && sf == 5 && x / 10 % 2 == 0) {
            continue; /* SIB1's own */
        }
        if (!burst(x * (int32_t)MS + part_off(s_air.msps, 0), per)) {
            return 0;
        }
        const uint32_t at = s_air.want - (uint32_t)part_off(s_air.msps, 0);
        if (cl_lte_front(&s_lte, s_iq, CL_BURST, 0, sf, start_of(at), &found, &snr) > 0.5f) {
            follow(at, found, 0.5f);
        }
        s_lte.turn = sib1 ? 0 : y;
        if (cl_lte_dci(&s_lte, sf, &d)) {
            hit = y;
            s_lte.locked = true;
            got = cl_lte_msg(&s_lte, sf, &d, &s_msg, s_out);
        }
    }
    if (hit < 0) {
        return 0;
    }
    if (hint) {
        *hint = hit;
    }
    const int x = first + hit;
    for (int i = 1; i < 36 && !got; i++) {
        const int part = i % parts;
        const int32_t o = part_off(s_air.msps, part);
        if (!burst(x * (int32_t)MS + o, per)) {
            return 0;
        }
        const uint32_t at = s_air.want - (uint32_t)o;
        if (cl_lte_front(&s_lte, s_iq, CL_BURST, part, x % 10, start_of(at), &found, &snr) > 0.5f && !part) {
            follow(at, found, 0.5f);
        }
        const bool have = !part && cl_lte_dci(&s_lte, x % 10, &d);
        if (part || have) {
            got = cl_lte_msg(&s_lte, x % 10, have ? &d : NULL, &s_msg, s_out);
        }
    }
    return got;
}
/* SIB1: subframe 5 of every eighth frame, always the same redundancy version. */
static bool lte_sib1(cl_cell_t *c)
{
    const int n = lte_message(c, 5, 1, 8, NULL);
    return n && cl_rrc_lte_sib1(s_out, n, &s_info);
}

/* ---- 5G ---- */

/* Finds its block and reads the MIB in it, which sets the epoch. Tuned so
 * that the co-processor's own leak stays outside the block. */
static bool nr_find(cl_cell_t *c, int rounds)
{
    const uint32_t khz = c->khz - 1920;
    if (!tune(khz, 16)) {
        return false;
    }
    const double cfo = s_ppm * 1e-3 * c->khz;
    const double off = (c->khz - khz) * 1e3 + cfo;
    aim(0, 2);
    for (int i = 0; i < 27 * rounds; i++) {
        if (!fetch()) {
            return false;
        }
        const uint32_t t = s_air.last;
        aim((i + 1) % 27 * (int32_t)PSS_STEP, 2);
        cl_hit_t h;
        cl_nr_mib_t m;
        if (cl_sync_find(s_iq, 16, off, true, c->pci, &h) < 0.03f) {
            continue;
        }
        clock_seen(&h, c->khz * 1e3, s_ppm);
        if (!cl_nr_mib(s_iq, CL_BURST, h.pos, c->pci, 128, cfo, &m)) {
            continue;
        }
        static const uint8_t FIRST[4] = {2, 8, 16, 22}; /* TS 38.213 4.1, case A */
        const int l = FIRST[m.ssb];
        const uint32_t into = (uint32_t)m.half * 5 * MS + (uint32_t)(l / 14) * MS +
                              (uint32_t)lrintf((float)(cl_symbol_at(l % 14) * 16e6));
        s_air.epoch = t + DELAY + (uint32_t)lrintf((float)h.pos) - into - stretched(m.sfn * (int32_t)FRAME);
        hold();
        c->level = h.level;
        c->half = (uint8_t)m.half;
        c->kssb = (uint8_t)m.kssb;
        c->coreset = (uint8_t)m.coreset;
        c->search = (uint8_t)m.search;
        c->dmrs = (uint8_t)m.dmrs;
        c->ssb = (uint8_t)m.ssb;
        /* 48 blocks in one symbol is what this reads (TS 38.213 table 13-1). */
        c->unread = m.scs30 || m.kssb > 23 || (m.coreset != 6 && m.coreset != 7);
        release(true);
        return true;
    }
    return false;
}
/* Where SIB1 is announced (TS 38.213 table 13-11): slots n0 and n0 + 1 of the
 * even frames (or odd), at one symbol. */
static void nr_monitor(const cl_cell_t *c, int *slot, int *sym)
{
    static const uint8_t O[16] = {0, 0, 2, 2, 5, 5, 7, 7, 0, 5, 0, 0, 2, 2, 5, 5};
    static const uint8_t S[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 1, 2, 1, 2};
    const int i = c->ssb;
    const int x = c->search;
    int twice = 2; /* 2 M */
    if (x < 8 && x % 2) {
        twice = 1;
    } else if (x == 8 || x == 9) {
        twice = 4;
    }
    *slot = (O[x] + i * twice / 2) % 20;
    *sym = twice == 1 && i % 2 ? 1 : S[x];
}
static uint32_t nr_coreset_khz(const cl_cell_t *c)
{
    const int rb = c->coreset == 6 ? 12 : 16;
    return c->khz - 1800 - 15u * c->kssb - 180u * (unsigned)rb + 4320;
}
static cl_nr_t nr_setup(const cl_cell_t *c)
{
    cl_nr_t q = {.pci = c->pci, .fc = nr_coreset_khz(c) * 1e3, .ppm = s_ppm, .dmrs = c->dmrs};
    q.crb = s_info.point_a - (c->coreset == 6 ? 12 : 16);
    memcpy(q.tda, s_info.tda, sizeof q.tda);
    memcpy(q.tda_b, s_info.tda_b, sizeof q.tda_b);
    return q;
}
static double nr_start(void)
{
    return start_of(s_air.want + LEAD) * 16e6;
}
static bool nr_sib1(cl_cell_t *c)
{
    int slot;
    int sym;
    int got = 0;
    bool keep = false;
    if (!tune(nr_coreset_khz(c), 16)) {
        return false;
    }
    cl_nr_t q = nr_setup(c);
    nr_monitor(c, &slot, &sym);
    q.sym = sym;
    /* It repeats every 16 frames, not always in each second one. Bursts come at
     * so even a pace that taking just the next could try the same few for
     * ever: always the soonest of those not tried yet. */
    uint32_t tried = 0;
    for (int i = 0; i < 48 && got <= 0; i++) {
        int32_t off = 0;
        uint32_t when = 0;
        int which = -1;
        for (int k = 0; k < 16; k++) {
            const int32_t o = (int32_t)(k / 2 * 2) * (int32_t)FRAME + (slot + k % 2) * (int32_t)MS - LEAD;
            const uint32_t t = tried >> k & 1 ? 0 : soonest(o, 16);
            if (!(tried >> k & 1) && (which < 0 || (int32_t)(t - when) < 0)) {
                which = k;
                when = t;
                off = o;
            }
        }
        tried |= 1u << which;
        tried = tried == 0xffff ? 0 : tried;
        const int s = slot + which % 2;
        if (!burst(off, 16)) {
            return false;
        }
        cl_nr_dci_t d;
        got = cl_nr_slot(&q, s_iq, CL_BURST, nr_start(), s % 10, false, keep, &d, s_out);
        keep |= d.found && !d.si;
        if (got < 0) {
            hold();
            c->unread = true;
            release(true);
            return false;
        }
    }
    return got > 0 && cl_rrc_nr_sib1(s_out, got, &s_info);
}
static bool nr_message(const cl_cell_t *c, int which)
{
    const int first = which * s_info.si_window;
    const int span = s_info.si_window;
    int slot;
    int sym;
    int hit = -1;
    int got = 0;
    cl_nr_t q = nr_setup(c);
    nr_monitor(c, &slot, &sym);
    const bool shared = s_info.osi_sym & 0x80; /* searched where SIB1 is */
    q.sym = shared ? sym : s_info.osi_sym;
    for (int i = 0; i < 2 * span && got <= 0; i++) {
        const int x = first + (hit >= 0 ? hit : i % span);
        if (shared && (x % 20 - slot + 20) % 20 > 1) {
            continue;
        }
        if (!burst(x * (int32_t)MS - LEAD, s_info.si[which].period)) {
            return false;
        }
        cl_nr_dci_t d;
        got = cl_nr_slot(&q, s_iq, CL_BURST, nr_start(), x % 10, true, hit >= 0, &d, s_out);
        if (d.found && d.si) {
            hit = x - first;
        }
        if (got < 0) {
            return false;
        }
    }
    return got > 0 && cl_rrc_nr_si(s_out, got, &s_info);
}

/* ---- a cell ---- */

/* The messages worth the time: who is near it, and its power. */
#define LTE_WANTED (1u << 2 | 1u << 4 | 1u << 5 | 1u << 6 | 1u << 7 | 1u << 24)
#define NR_WANTED  (1u << 4 | 1u << 5)

static void info_put(cl_cell_t *c)
{
    hold();
    c->info = s_info;
    release(true);
}
/* What to read of a cell: whose it is, and only if 16 MS/s show it whole;
 * whose it is; or every message. */
typedef enum {
    READ_NARROW,
    READ_NAME,
    READ_WHOLE
} read_t;

/* The other messages SIB1 lists that say something wanted; false if any was
 * not read. */
static bool read_messages(cl_cell_t *c)
{
    bool all = true;
    const uint32_t want = c->nr ? NR_WANTED : LTE_WANTED;
    int todo = 0;
    int done = 0;
    int hint = 0;
    for (int i = 0; i < s_info.si_count; i++) {
        todo += (s_info.si[i].sibs & want) && !s_info.si[i].on_demand;
    }
    for (int i = 0; i < s_info.si_count && !gone() && s_air.s; i++) {
        const cl_si_t *m = &s_info.si[i];
        if (!(m->sibs & want) || m->on_demand) {
            continue;
        }
        step(2 + done++, 2 + todo);
        bool got;
        if (c->nr) {
            got = nr_message(c, i);
        } else {
            const int n = lte_message(c, i * s_info.si_window, s_info.si_window, m->period, &hint);
            got = n && cl_rrc_lte_si(s_out, n, &s_info);
        }
        all &= got;
        info_put(c);
    }
    return all;
}

static bool cell_read(cl_cell_t *c, read_t what)
{
    const bool whole = what == READ_WHOLE;
    hold();
    s_st.cell = (int)(c - s_st.cells);
    if (whole) { /* a search goes on counting its own */
        s_st.step = 0;
        s_st.steps = 3;
        s_st.since_us = esp_timer_get_time();
    }
    release(true);
    memset(&s_info, 0, sizeof s_info);
    bool ok = false;
    if (c->nr) {
        ok = nr_find(c, 2);
        if (ok && !gone()) {
            if (whole) {
                step(1, 3);
            }
            ok = !c->unread && nr_sib1(c);
        }
    } else {
        ok = tune(c->khz, rate_of(c)) && lte_find(c, s_air.msps) &&
             lte_mib(c, s_air.msps, what == READ_NARROW ? 12 : 40);
        if (what == READ_NARROW && rate_of(c) != s_air.msps) {
            return false; /* its turn comes with the other wide ones */
        }
        if (ok && !gone() && rate_of(c) != s_air.msps) {
            /* Wider than this rate shows: again from its own. */
            ok = tune(c->khz, 40) && lte_find(c, 40) && lte_mib(c, 40, 40);
        }
        if (ok && !gone()) {
            if (whole) {
                step(1, 3);
            }
            ok = lte_sib1(c);
        }
    }
    if (gone() || !s_air.s) {
        return false;
    }
    if (!ok) {
        hold();
        c->weak = !c->unread;
        release(true);
        return false;
    }
    info_put(c);
    bool all = true;
    if (whole) {
        all = read_messages(c);
        if (gone() || !s_air.s) {
            return false;
        }
    }
    hold();
    c->weak = !all;
    c->complete = whole && all;
    release(true);
    return all;
}

/* Held. */
/* It has just been received. With the state held. */
static void renew(cl_cell_t *c)
{
    c->old = false;
    c->seen = os_time_is_set() ? os_time_now() : 0;
}
static void history_add(float level)
{
    if (s_st.history_count == CL_HISTORY) {
        memmove(s_st.history, s_st.history + 1, (CL_HISTORY - 1) * sizeof(float));
        s_st.history_count--;
    }
    s_st.history[s_st.history_count++] = level;
}

/* Its level each second, until something else is asked. */
static void cell_watch(cl_cell_t *c, bool found)
{
    int misses = 0;
    float shown = c->level;
    if (!found) {
        found = c->nr ? nr_find(c, 1) : tune(c->khz, rate_of(c)) && lte_find(c, s_air.msps);
    }
    if (gone() || !s_air.s) {
        return;
    }
    const uint32_t khz = c->nr ? nr_coreset_khz(c) : c->khz;
    while (!gone() && s_air.s) {
        float level = CL_LEVEL_NONE;
        if (found) {
            /* 4G: subframe 0's signals; 5G: its block's, whose place the MIB gave. */
            static const uint8_t FIRST[4] = {2, 8, 16, 22};
            const int l = FIRST[c->ssb & 3];
            const int32_t at = c->nr ? (c->half * 5 + l / 14) * (int32_t)MS +
                                           (int32_t)lrintf((float)(cl_symbol_at(l % 14) * 16e6))
                                     : PSS_LTE;
            if (!tune(khz, rate_of(c)) || !burst(at - 2400, c->nr ? 2 : 1)) {
                return;
            }
            cl_hit_t h;
            const double off = (c->khz - (double)khz) * 1e3 + s_ppm * 1e-3 * c->khz;
            if (cl_sync_find(s_iq, s_air.msps, off, c->nr, c->pci, &h) > 0.01f) {
                const double ticks = h.pos * 16 / s_air.msps + DELAY;
                follow(s_air.want + 2400, (ticks - DELAY) / 16e6, 0.3f);
                shown += (h.level - shown) * 0.6f;
                level = shown;
                misses = 0;
            } else if (++misses < 4) {
                level = shown;
            }
        }
        hold();
        if (level > CL_LEVEL_NONE) {
            c->level = level;
            renew(c);
        }
        history_add(level);
        release(true);
        for (int i = 0; i < 8 && !gone(); i++) {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
}

/* ---- the search ---- */

static cl_cell_t *cell_for(const cl_hit_t *h)
{
    const uint32_t khz = (uint32_t)(h->hz / 1000 + 0.5);
    for (int i = 0; i < s_st.count; i++) {
        cl_cell_t *c = &s_st.cells[i];
        if (!cl_by_lora(c) && c->nr == h->nr && c->pci == h->pci && c->khz + 700 > khz && c->khz < khz + 700) {
            return c;
        }
    }
    return NULL;
}

typedef struct {
    cl_hit_t h;
    int seen;
} found_t;
static found_t s_found[24];
static int s_found_count;

static void found_add(const cl_hit_t *h)
{
    for (int i = 0; i < s_found_count; i++) {
        found_t *f = &s_found[i];
        if (f->h.nr == h->nr && f->h.pci == h->pci && fabs(f->h.hz - h->hz) < 7e5) {
            f->seen++;
            if (h->pss * h->sss > f->h.pss * f->h.sss) {
                f->h = *h;
            }
            return;
        }
    }
    if (s_found_count < (int)(sizeof s_found / sizeof s_found[0])) {
        s_found[s_found_count++] = (found_t){*h, 1};
    }
}

static float s_spec[64];
static void spectrum_put(int band, uint32_t khz, int bursts)
{
    hold();
    for (int i = 12; i < 52; i++) {
        const int at = ((int)khz + (i - 32) * CL_SPEC_KHZ - (int)CL_BAND[band].lo_khz) / CL_SPEC_KHZ;
        if (at >= 0 && at < CL_SPEC_MAX) {
            /* The converter's own offset sits in the middle. */
            const float v = i == 32 || i == 31 ? (s_spec[30] + s_spec[33]) / 2 : s_spec[i];
            s_st.spec[band][at] = 10 * log10f(v / (float)bursts + 1e-3f);
        }
    }
    release(false);
}

/* Seen once and not clearly: noise, or a cell so weak that it was luck. Looks
 * for that one alone, twice through the places it can be in. */
static bool found_again(found_t *f, uint32_t khz)
{
    const int steps = f->h.nr ? 27 : 7;
    const int frames = f->h.nr ? 2 : 1;
    const double off = f->h.hz - khz * 1e3 + s_ppm * 1e-6 * f->h.hz;
    aim(0, frames);
    for (int i = 0; i < (f->h.nr ? steps : 2 * steps); i++) {
        if (!fetch()) {
            return false;
        }
        aim((i + 1) % steps * (int32_t)PSS_STEP, frames);
        cl_hit_t h;
        /* Over 1400 bursts without the cell, none passes 0.035. */
        if (cl_sync_find(s_iq, 16, off, f->h.nr, f->h.pci, &h) > 0.05f) {
            f->seen++;
            break;
        }
    }
    return true;
}

/* Whether the window's spectrum, of so many bursts, is flat and near the lowest
 * floor seen, which it lowers. */
static bool window_quiet(int bursts, float *floor_db)
{
    float hi = -99;
    float lo = 99;
    for (int j = 13; j < 51; j++) {
        if (j >= 30 && j <= 33) {
            continue;
        }
        const float v =
            10 * log10f((s_spec[j - 1] + s_spec[j] + s_spec[j + 1]) / (3 * (float)bursts) + 1e-3f);
        hi = v > hi ? v : hi;
        lo = v < lo ? v : lo;
    }
    *floor_db = lo < *floor_db ? lo : *floor_db;
    return hi < *floor_db + 3;
}

/* A place in the list for one more, or in a full one an old one's; NULL: none.
 * With the state held. */
static cl_cell_t *place(void)
{
    if (s_st.count < CL_CELLS_MAX) {
        return &s_st.cells[s_st.count++];
    }
    for (int i = 0; i < s_st.count; i++) {
        if (s_st.cells[i].old) {
            return &s_st.cells[i];
        }
    }
    return NULL;
}

/* The window's cells that are sure, or were found again, into the list. */
static void found_put(void)
{
    hold();
    for (int i = 0; i < s_found_count; i++) {
        const found_t *f = &s_found[i];
        if (f->seen < 2 && f->h.sss < CL_SSS_SURE) {
            continue;
        }
        cl_cell_t *c = cell_for(&f->h);
        if (!c) {
            c = place();
            if (c) {
                memset(c, 0, sizeof *c);
                c->nr = f->h.nr;
                c->pci = (uint16_t)f->h.pci;
                c->khz = (uint32_t)(f->h.hz / 1000 + 0.5);
            }
        }
        if (c) {
            renew(c);
            c->level = f->h.level;
        }
    }
    release(true);
}

/* 10 MHz around khz. A 4G cell shows every 5 ms and a 5G one every 20: the
 * bursts walk through both. A quiet window is searched for 4G only once: a 5G
 * carrier with nobody on it is as quiet as an empty one between its blocks. */
static bool window(int band, uint32_t khz, float *floor_db)
{
    enum {
        ROUND = 7,
        LTE = 14,
        ALL = 27
    };
    s_found_count = 0;
    memset(s_spec, 0, sizeof s_spec);
    if (!tune(khz, 16)) {
        return false;
    }
    aim(0, 2);
    int lte = LTE;
    for (int i = 0; i < ALL; i++) {
        if (!fetch()) {
            return false;
        }
        aim((i + 1) * (int32_t)PSS_STEP, 2);
        cl_hit_t hits[CL_HITS_MAX];
        const float ppm = s_ppm;
        const unsigned what = (i < lte ? CL_4G : 0u) | CL_5G;
        const int k = cl_sync_search(s_iq, khz * 1e3, ppm, what, hits);
        cl_sync_spectrum(NULL, s_spec, 64);
        for (int j = 0; j < k; j++) {
            clock_seen(&hits[j], khz * 1e3, 0);
            found_add(&hits[j]);
        }
        if (i == ROUND - 1 && !s_found_count) {
            if (window_quiet(ROUND, floor_db)) {
                lte = ROUND;
            }
        }
    }
    spectrum_put(band, khz, ALL);
    for (int i = 0; i < s_found_count; i++) {
        if (s_found[i].seen < 2 && s_found[i].h.sss < CL_SSS_SURE && !found_again(&s_found[i], khz)) {
            return false;
        }
    }
    found_put();
    return true;
}

/* What the last search left. The layout is the struct's own: another size or
 * version is not read. */
#define FILE_NAME    "cells.bin"
#define FILE_VERSION 3u
typedef struct {
    uint32_t version, size;
    int32_t count;
    float ppm;
    float lora_ppm; /* the LR2021's clock, by NB-IoT's cells or 2G's */
    bool ppm_known, lora_known, spec_ok[CL_BANDS];
    float spec[CL_BANDS][CL_SPEC_MAX];
    cl_cell_t cells[CL_CELLS_MAX];
} saved_t;
static saved_t s_saved;
static float s_lora_ppm;
static bool s_lora_known;

static void save(void)
{
    memset(&s_saved, 0, sizeof s_saved);
    s_saved.version = FILE_VERSION;
    s_saved.size = sizeof s_saved;
    s_saved.count = s_st.count;
    s_saved.ppm = s_ppm;
    s_saved.ppm_known = s_ppm_known;
    s_saved.lora_ppm = s_lora_ppm;
    s_saved.lora_known = s_lora_known;
    memcpy(s_saved.spec_ok, s_st.spec_ok, sizeof s_saved.spec_ok);
    memcpy(s_saved.spec, s_st.spec, sizeof s_saved.spec);
    memcpy(s_saved.cells, s_st.cells, sizeof s_saved.cells);
    os_appdata_write(FILE_NAME, &s_saved, sizeof s_saved);
}
static void load(void)
{
    const int n = os_appdata_read(FILE_NAME, &s_saved, sizeof s_saved);
    if (n != (int)sizeof s_saved || s_saved.version != FILE_VERSION || s_saved.size != sizeof s_saved ||
        s_saved.count < 0 || s_saved.count > CL_CELLS_MAX) {
        return;
    }
    if (s_saved.ppm_known) {
        ppm_add(clipf(s_saved.ppm, 40)); /* one voice among the new ones */
    }
    s_lora_ppm = s_saved.lora_ppm;
    s_lora_known = s_saved.lora_known;
    s_st.scanned = true;
    s_st.count = s_saved.count;
    memcpy(s_st.spec_ok, s_saved.spec_ok, sizeof s_st.spec_ok);
    memcpy(s_st.spec, s_saved.spec, sizeof s_st.spec);
    memcpy(s_st.cells, s_saved.cells, sizeof s_st.cells);
}

/* ---- the LR2021: 2G ---- */

#define CL_G_FIRST_KHZ 925200
#define CL_G_CHANNELS  174 /* 900 MHz: 975 to 1023, 0 to 124 */
#define CL_N_FIRST_KHZ 791100
#define CL_N_CHANNELS  299 /* 800 MHz, every 100 kHz */

static bool lora_tune(uint32_t khz)
{
    radio_off();
    switch (cl_g_tune(khz)) {
    case CL_G_OK:
        return true;
    case CL_G_NO_MEMORY:
        return fail(CL_NO_MEMORY);
    default:
        return gone() ? false : fail(CL_RADIO_FAILED);
    }
}
/* The chip's dBm on the others' scale, where 15 is just found. */
static float lora_scale(float dbm)
{
    return dbm + 110;
}
static void lora_spec(int band, uint32_t khz, float dbm)
{
    float *v = s_st.spec[band];
    const int at = (int)(khz - CL_BAND[band].lo_khz) / cl_band_step(band);
    v[at] = lora_scale(dbm);
    if (at == 1) { /* the band's edge is not a channel */
        v[0] = v[at];
    }
}

/* ITS WORK RUNS ON CORE 0, by the search's second task: the radio's own
 * reader takes half of core 1, and the two between them left it no idle time. */
static void elsewhere(void (*fn)(int lane));

static cl_gsm_info_t s_g;
static cl_cell_t *s_g_cell;
static uint16_t gsm_band(uint32_t khz)
{
    if (khz < 900000) {
        return 850;
    }
    return khz < 1800000 ? 900 : 1800;
}
/* What the messages have said so far, into the cell. */
static void gsm_put(void)
{
    cl_cell_t *c = s_g_cell;
    memset(&s_info, 0, sizeof s_info);
    if (s_g.seen & (1 << 3 | 1 << 4)) {
        s_info.plmn_count = 1;
        s_info.plmn[0] = (cl_plmn_t){.mcc = s_g.mcc, .mnc = s_g.mnc, .mnc_digits = s_g.mnc_digits};
        s_info.has_tac = true;
        s_info.tac = s_g.lac;
    }
    if (s_g.seen & 1 << 3) {
        s_info.sib1 = true;
        s_info.cell_id = s_g.ci;
        s_info.barred = s_g.barred;
    }
    s_info.band = CL_BAND[CL_BAND_2G].name;
    s_info.sibs = s_g.seen;
    for (int i = 0; i < s_g.near_count && s_info.nb_count < CL_NB_MAX; i++) {
        const uint32_t khz = cl_arfcn_khz(s_g.near[i]);
        if (khz && khz != c->khz) {
            s_info.nb[s_info.nb_count++] = (cl_nb_t){.tech = 2,
                .band = gsm_band(khz),
                .khz = khz,
                .khz_top = khz,
                .channels = 1};
        }
    }
    hold();
    c->info = s_info;
    c->own_count = s_g.own_count;
    c->near_count = s_g.near_count;
    memcpy(c->own, s_g.own, sizeof c->own);
    memcpy(c->near, s_g.near, sizeof c->near);
    if (s_st.job == CL_READ) {
        int n = 0;
        for (int k = 1; k <= 4; k++) {
            n += s_g.seen >> k & 1;
        }
        s_st.step = n;
        s_st.steps = 4;
    }
    release(true);
}

/* The beacons on a channel, into the list, each asked at once whose it is: its
 * station repeats that every half second, less than coming back would take.
 * *cut: the radio's stream broke before all was read, so the channel is worth
 * another go; a cell not named by then is kept only on the last. */
static bool gsm_channel(uint32_t khz, bool last, bool *cut)
{
    cl_beacon_t b[CL_G_BEACONS];
    float dbm;
    *cut = true;
    if (!lora_tune(khz)) {
        return false;
    }
    const int n = cl_g_look(b, &dbm);
    if (n < 0) {
        return !gone();
    }
    const int stream = cl_g_stream();
    hold();
    lora_spec(CL_BAND_2G, khz, dbm);
    release(false);
    for (int i = 0; i < n && !gone(); i++) {
        /* Ten check bits pass by chance now and then: a message, whose forty do
         * not, says it is there. */
        static cl_cell_t probe;
        memset(&probe, 0, sizeof probe);
        probe = (cl_cell_t){.gsm = true, .khz = khz, .pci = (uint16_t)b[i].bsic, .level = lora_scale(dbm)};
        memset(&s_g, 0, sizeof s_g);
        s_g_cell = &probe;
        unsigned heard = 0;
        cl_g_read(&b[i], false, &s_g, &heard, gsm_put);
        const bool broke = cl_g_stream() != stream;
        probe.weak = !(s_g.seen & 1 << 3);
        if (!s_g.seen || (probe.weak && broke && !last)) {
            if (broke) {
                return !gone();
            }
            continue;
        }
        cl_n_clock(b[i].off / ((float)khz * 1e-3f));
        hold();
        bool there = false; /* from the go before */
        for (int k = 0; k < s_st.count; k++) {
            there = there || (s_st.cells[k].gsm && s_st.cells[k].khz == khz && s_st.cells[k].pci == probe.pci);
        }
        cl_cell_t *to = there ? NULL : place();
        if (to) {
            renew(&probe);
            *to = probe;
        }
        release(true);
        if (broke) {
            return !gone();
        }
    }
    *cut = false;
    return !gone();
}
static bool gsm_sweep(int total)
{
    enum {
        GOES = 3
    };
    for (int i = 0; i < CL_G_CHANNELS; i++) {
        step(i, total);
        bool cut = true;
        for (int go = 0; go < GOES && cut; go++) {
            if (!gsm_channel(CL_G_FIRST_KHZ + CL_G_KHZ * (uint32_t)i, go == GOES - 1, &cut)) {
                return false;
            }
        }
        /* The core's idle task has to run now and then. */
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    hold();
    s_st.spec_ok[CL_BAND_2G] = true;
    release(true);
    return true;
}
/* A band's levels alone. */
static bool lora_measure(int band)
{
    const int every = cl_band_step(band);
    const uint32_t first = band == CL_BAND_2G ? CL_G_FIRST_KHZ : CL_N_FIRST_KHZ;
    const int count = band == CL_BAND_2G ? CL_G_CHANNELS : CL_N_CHANNELS;
    for (int i = 0; i < count; i++) {
        const uint32_t khz = first + (uint32_t)(every * i);
        float dbm;
        step(i, count);
        if (!lora_tune(khz)) {
            return false;
        }
        if (cl_g_level(&dbm)) {
            hold();
            lora_spec(band, khz, dbm);
            release(true);
        }
        if (gone()) {
            return false;
        }
    }
    hold();
    s_st.spec_ok[band] = true;
    release(true);
    return true;
}

/* Finds the cell's beacon again. */
static bool gsm_find(cl_cell_t *c, cl_beacon_t *b)
{
    for (int t = 0; t < 3 && !gone(); t++) {
        cl_beacon_t all[CL_G_BEACONS];
        float dbm;
        if (!lora_tune(c->khz)) {
            return false;
        }
        const int n = cl_g_look(all, &dbm);
        for (int i = 0; i < n; i++) {
            if (all[i].bsic == c->pci) {
                *b = all[i];
                hold();
                c->level = lora_scale(dbm);
                release(true);
                return true;
            }
        }
    }
    return false;
}
/* Everything it says; false when it was not found, or not all came. */
static bool gsm_read(cl_cell_t *c, cl_beacon_t *b)
{
    hold();
    s_st.cell = (int)(c - s_st.cells);
    s_st.step = 0;
    s_st.steps = 4;
    s_st.since_us = esp_timer_get_time();
    release(true);
    memset(&s_g, 0, sizeof s_g);
    s_g_cell = c;
    unsigned heard = 0;
    bool all = false;
    /* A stream that breaks is started again, and what it said counts. */
    for (int go = 0; go < 4 && !all; go++) {
        if (!gsm_find(c, b)) {
            if (!gone() && s_st.err == CL_OK) {
                hold();
                c->weak = true;
                release(true);
            }
            return false;
        }
        const int stream = cl_g_stream();
        all = cl_g_read(b, true, &s_g, &heard, gsm_put);
        if (cl_g_stream() == stream || gone()) {
            break;
        }
    }
    if (!gone()) {
        hold();
        c->weak = !all;
        c->complete = all;
        release(true);
    }
    return true;
}

/* ---- the LR2021: NB-IoT ---- */

static cl_info_t s_n; /* what is being read has said */
static cl_iot_t s_iot;
/* What the messages have said so far, into the cell. */
static void iot_put(int done, int of)
{
    cl_cell_t *c = s_g_cell;
    hold();
    c->info = s_n;
    c->ports = (uint8_t)s_iot.mib.ports;
    c->place = (uint8_t)s_iot.mib.place;
    c->level = lora_scale(s_iot.dbm);
    if (s_st.job == CL_READ) {
        s_st.step = done;
        s_st.steps = of;
    }
    release(true);
}
/* The cells on a carrier, into the list. A synchronisation signal answers by
 * chance now and then: only one that says whose it is counts. `then` is the
 * channel after it. *cut as in gsm_channel(). */
static bool iot_channel(uint32_t khz, uint32_t then, bool *cut)
{
    cl_iot_t all[CL_N_CELLS];
    *cut = true;
    if (!lora_tune(khz)) {
        return false;
    }
    const int n = cl_n_look(khz, all, then);
    if (n < 0) {
        return !gone();
    }
    hold();
    lora_spec(CL_BAND_IOT, khz, cl_g_dbm());
    release(false);
    for (int i = 0; i < n && !gone(); i++) {
        bool there = false; /* from the go before */
        for (int k = 0; k < s_st.count; k++) {
            const cl_cell_t *c = &s_st.cells[k];
            there = there || (c->iot && c->khz == khz && c->pci == all[i].pci);
        }
        /* The stream started over: what was found is to be found again. */
        cl_iot_t now[CL_N_CELLS];
        int m = 0;
        if (!there) {
            m = lora_tune(khz) ? cl_n_look(khz, now, 0) : -1;
            if (m < 0) {
                return !gone();
            }
        }
        for (int k = 0; k < m; k++) {
            if (now[k].pci != all[i].pci) {
                continue;
            }
            static cl_cell_t probe;
            memset(&probe, 0, sizeof probe);
            memset(&s_n, 0, sizeof s_n);
            probe = (cl_cell_t){.iot = true, .khz = khz, .pci = (uint16_t)now[k].pci};
            s_g_cell = &probe;
            s_iot = now[k];
            const cl_n_read_t got = cl_n_read(khz, &s_iot, false, &s_n, iot_put);
            if (got == CL_N_LOST) {
                return !gone();
            }
            if (got == CL_N_NONE) {
                break;
            }
            hold();
            cl_cell_t *to = place();
            if (to) {
                renew(&probe);
                *to = probe;
            }
            release(true);
        }
    }
    *cut = false;
    return !gone();
}
static bool iot_sweep(int from, int total)
{
    enum {
        GOES = 3
    };
    for (int i = 0; i < CL_N_CHANNELS; i++) {
        const uint32_t khz = CL_N_FIRST_KHZ + CL_N_KHZ * (uint32_t)i;
        step(from + i, total);
        bool cut = true;
        for (int go = 0; go < GOES && cut; go++) {
            if (!iot_channel(khz, i + 1 < CL_N_CHANNELS ? khz + CL_N_KHZ : 0, &cut)) {
                return false;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    hold();
    s_st.spec_ok[CL_BAND_IOT] = true;
    release(true);
    return true;
}
/* Finds the cell again, into s_iot. */
static bool iot_find(cl_cell_t *c)
{
    for (int t = 0; t < 3 && !gone(); t++) {
        cl_iot_t all[CL_N_CELLS];
        if (t) {
            cl_n_clock_forget();
        }
        if (!lora_tune(c->khz)) {
            return false;
        }
        const int n = cl_n_look(c->khz, all, 0);
        for (int i = 0; i < n; i++) {
            if (all[i].pci == c->pci) {
                s_iot = all[i];
                return true;
            }
        }
    }
    return false;
}
static bool iot_read(cl_cell_t *c)
{
    hold();
    s_st.cell = (int)(c - s_st.cells);
    s_st.step = 0;
    s_st.steps = 3;
    s_st.since_us = esp_timer_get_time();
    release(true);
    cl_n_read_t got = CL_N_LOST;
    for (int go = 0; go < 4 && got == CL_N_LOST && !gone(); go++) {
        if (!iot_find(c)) {
            got = CL_N_NONE;
            break;
        }
        memset(&s_n, 0, sizeof s_n);
        s_g_cell = c;
        got = cl_n_read(c->khz, &s_iot, true, &s_n, iot_put);
    }
    if (!gone() && s_st.err == CL_OK) {
        hold();
        c->weak = got != CL_N_WHOLE;
        c->complete = got == CL_N_WHOLE;
        release(true);
    }
    return got >= CL_N_NAMED;
}

/* ---- the LR2021's jobs ---- */

static bool lora_read(cl_cell_t *c, cl_beacon_t *b)
{
    return c->iot ? iot_read(c) : gsm_read(c, b);
}
static bool lora_find(cl_cell_t *c, cl_beacon_t *b)
{
    return c->iot ? iot_find(c) : gsm_find(c, b);
}
static bool lora_follow(cl_cell_t *c, cl_beacon_t *b, float *dbm)
{
    if (!c->iot) {
        return cl_g_follow(b, dbm);
    }
    const bool there = cl_n_follow(&s_iot);
    *dbm = s_iot.dbm;
    return there;
}
static void lora_watch(cl_cell_t *c, cl_beacon_t *b, bool found)
{
    int misses = 0;
    float shown = c->level;
    while (!gone() && s_st.err == CL_OK) {
        float level = CL_LEVEL_NONE;
        float dbm;
        if (!found) {
            found = lora_find(c, b);
            misses = 0;
        }
        if (found && lora_follow(c, b, &dbm)) {
            shown += (lora_scale(dbm) - shown) * 0.6f;
            level = shown;
            misses = 0;
        } else if (found) {
            level = ++misses < 4 ? shown : CL_LEVEL_NONE;
            found = misses < 4;
        }
        if (gone() || s_st.err != CL_OK) {
            return;
        }
        hold();
        if (level > CL_LEVEL_NONE) {
            c->level = level;
            renew(c);
        }
        history_add(level);
        release(true);
        for (int i = 0; i < 9 && !gone(); i++) {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
}
static struct {
    int total; /* the sweep's */
    unsigned want;
    cl_cell_t *cell;
    cl_beacon_t beacon;
    bool found;
} s_g_job;
static int count_iot(void)
{
    int n = 0;
    for (int i = 0; i < s_st.count; i++) {
        n += s_st.cells[i].iot;
    }
    return n;
}
static void sweep_lane(int lane)
{
    (void)lane;
    const bool gsm = s_g_job.want & CL_WANT_2G;
    float ppm;
    cl_n_clock_forget();
    if ((gsm && !gsm_sweep(s_g_job.total)) || !(s_g_job.want & CL_WANT_IOT)) {
        return;
    }
    /* Without a beacon to say it, the clock is the last search's. It may be
     * another board's, on a card that moved: finding nothing with it, once more
     * without. */
    const bool kept = !cl_n_clock_known(&ppm) && s_lora_known;
    if (kept) {
        cl_n_clock(s_lora_ppm);
    }
    const int from = gsm ? CL_G_CHANNELS : 0;
    bool done = iot_sweep(from, s_g_job.total);
    if (done && kept && !count_iot()) {
        cl_n_clock_forget();
        done = iot_sweep(from, s_g_job.total);
    }
    if (done && count_iot() && cl_n_clock_known(&ppm)) {
        s_lora_ppm = ppm;
        s_lora_known = true;
    }
}
static void read_lane(int lane)
{
    (void)lane;
    s_g_job.found = lora_read(s_g_job.cell, &s_g_job.beacon);
}
static void watch_lane(int lane)
{
    (void)lane;
    lora_watch(s_g_job.cell, &s_g_job.beacon, s_g_job.found);
}
/* One cell's screen: read it if it has not been, or again, and follow it. */
static void lora_open(cl_cell_t *c, bool again)
{
    s_g_job.cell = c;
    s_g_job.found = false;
    if (again || !c->complete) {
        elsewhere(read_lane);
        if (!gone() && s_st.err == CL_OK) {
            save();
        }
    }
    if (!gone() && s_st.err == CL_OK) {
        hold();
        s_st.job = CL_WATCH;
        release(true);
        elsewhere(watch_lane);
    }
}

static int windows(int band)
{
    return (int)((CL_BAND[band].hi_khz - CL_BAND[band].lo_khz) / 10000);
}
/* THE CLOCK, BEFORE THE FIRST SEARCH. A crystal more than some 3 ppm off, which
 * is within what it is sold for, puts every cell outside the search's reach.
 * The strongest windows are searched wider until a clear cell or two give the
 * error away. One look at each window says which those are. False: the radio
 * stopped. Nothing clear anywhere leaves the clock as it was. */
static bool clock_find(void)
{
    enum {
        WINDOWS = 32,
        TRIES = 4,
        LOOKS = 27, /* as many as a window's search */
        ENOUGH = 3
    };
    uint32_t at[WINDOWS];
    float level[WINDOWS];
    int n = 0;
    for (int b = 0; b < WIDE_BANDS; b++) {
        for (int w = 0; w < windows(b) && n < WINDOWS; w++, n++) {
            at[n] = CL_BAND[b].lo_khz + 5000 + 10000 * (uint32_t)w;
            if (!tune(at[n], 16) || !burst(0, 1)) {
                return false;
            }
            memset(s_spec, 0, sizeof s_spec);
            cl_sync_spectrum(s_iq, s_spec, 64);
            level[n] = 0;
            for (int i = 13; i < 51; i++) {
                level[n] += i >= 30 && i <= 33 ? 0 : s_spec[i]; /* the converter's own offset */
            }
        }
    }
    s_ppm_n = 0;
    for (int t = 0; t < TRIES && !s_ppm_n; t++) {
        int top = 0;
        for (int i = 1; i < n; i++) {
            top = level[i] > level[top] ? i : top;
        }
        level[top] = -1;
        if (!tune(at[top], 16)) {
            return false;
        }
        aim(0, 2);
        for (int i = 0; i < LOOKS && s_ppm_n < ENOUGH; i++) {
            if (!fetch()) {
                return false;
            }
            aim((i + 1) * (int32_t)PSS_STEP, 2);
            cl_hit_t hits[CL_HITS_MAX];
            const int k = cl_sync_search(s_iq, at[top] * 1e3, 0, CL_4G | CL_5G | CL_WIDE, hits);
            for (int j = 0; j < k; j++) {
                clock_seen(&hits[j], at[top] * 1e3, 0);
            }
        }
    }
    return true;
}

#define WINDOW_STEPS 10 /* a window takes as long as so many of the LR2021's channels */
/* Every window of the co-processor's bands once. False when the app or the radio went. */
static bool sweep(int from, int total, float *floor_db)
{
    /* 1900 first: in most of the world nothing answers phones there, which
     * shows how quiet an empty window is. */
    static const uint8_t ORDER[WIDE_BANDS] = {1, 0, 2, 3};
    int done = 0;
    for (int b = 0; b < WIDE_BANDS; b++) {
        const int band = ORDER[b];
        for (int w = 0; w < windows(band); w++) {
            step(from + WINDOW_STEPS * done++, total);
            if (!window(band, CL_BAND[band].lo_khz + 5000 + 10000 * (uint32_t)w, floor_db)) {
                return false;
            }
        }
        hold();
        s_st.spec_ok[band] = true;
        release(true);
    }
    return true;
}

/* The 4G and 5G cells found. */
static int count_wide(void)
{
    int n = 0;
    for (int i = 0; i < s_st.count; i++) {
        n += !cl_by_lora(&s_st.cells[i]);
    }
    return n;
}
static void name_all(void);
static unsigned want_of(const cl_cell_t *c)
{
    if (c->iot) {
        return CL_WANT_IOT;
    }
    return c->gsm ? CL_WANT_2G : CL_WANT_WIDE;
}

/* `go_on`: a search the Wi-Fi stopped, whose LR2021's part is done. */
static void scan(unsigned want, bool go_on)
{
    const bool wide = want & CL_WANT_WIDE;
    const unsigned lora = go_on ? 0 : want & (CL_WANT_2G | CL_WANT_IOT);
    int total = 0;
    float floor_db = 99;
    for (int b = 0; b < WIDE_BANDS && wide; b++) {
        total += WINDOW_STEPS * windows(b);
    }
    const int first =
        (lora & CL_WANT_2G ? CL_G_CHANNELS : 0) + (lora & CL_WANT_IOT ? CL_N_CHANNELS : 0);
    cl_err_t err_2g = CL_OK;
    total += first;
    hold();
    int kept = 0;
    for (int i = 0; i < s_st.count; i++) {
        const cl_cell_t *c = &s_st.cells[i];
        if (!(want & want_of(c)) || (go_on && cl_by_lora(c))) {
            s_st.cells[kept] = *c;
            s_st.cells[kept++].old |= !(want & want_of(c));
        }
    }
    s_st.count = kept;
    s_st.scanned = false;
    s_st.naming = false;
    s_st.since_us = esp_timer_get_time();
    release(true);
    if (first) {
        s_g_job.total = total;
        s_g_job.want = lora;
        elsewhere(sweep_lane);
        if (gone()) {
            return;
        }
        hold();
        if (wide) { /* the other radio works without this one */
            err_2g = s_st.err;
            s_st.err = CL_OK;
        }
        s_st.scanned = s_st.count > 0; /* what there is stays if the other radio does not start */
        release(true);
        if (s_st.count) {
            save();
        }
    }
    if (!wide) {
        hold();
        s_st.scanned = true;
        if (!want) {
            s_st.err = CL_NO_RADIO;
        }
        release(true);
        save();
        return;
    }
    /* The kept clock may be another board's, on a card that moved: finding
     * nothing with it, look for this one's and search once more. */
    bool sought = !s_ppm_known;
    if (sought && !clock_find()) {
        return;
    }
    for (;;) {
        if (!sweep(first, total, &floor_db)) {
            return;
        }
        if (count_wide() || sought) {
            break;
        }
        sought = true;
        if (!clock_find()) {
            return;
        }
        if (!s_ppm_n) {
            break; /* no cell clear enough: the same search would find the same */
        }
    }
    hold();
    s_st.scanned = true;
    s_st.naming = true;
    release(true);
    save();
    name_all();
    if (!gone() && s_st.err == CL_OK && err_2g != CL_OK) {
        fail(err_2g);
    }
}
/* Whose each one is: first those this rate shows whole, then the wide ones. The
 * LR2021's said it as they were found. */
static void name_all(void)
{
    const int count = count_wide();
    int done = 0;
    for (int i = 0; i < s_st.count; i++) {
        cl_cell_t *c = &s_st.cells[i];
        if (cl_by_lora(c)) {
            continue;
        }
        step(done++, 2 * count);
        if (!c->nr) {
            cell_read(c, READ_NARROW);
        }
        if (gone() || !s_air.s) {
            return;
        }
    }
    int left = 0;
    for (int i = 0; i < s_st.count; i++) {
        left += !cl_by_lora(&s_st.cells[i]) && !s_st.cells[i].info.sib1;
    }
    done = 0;
    for (int rate = 16; rate <= 40; rate += 24) {
        for (int i = 0; i < s_st.count; i++) {
            cl_cell_t *c = &s_st.cells[i];
            if (rate_of(c) != rate || c->info.sib1) {
                continue;
            }
            const int at = count + done++;
            if (c->nr || c->nrb > 50) { /* the narrow ones had their turn above */
                cell_read(c, READ_NAME);
            } else {
                hold();
                c->weak = true;
                release(true);
            }
            if (gone() || !s_air.s) {
                return;
            }
            step(at + 1, count + left);
        }
    }
    save();
}

static void measure(int band)
{
    if (band >= CL_BAND_2G) {
        if (lora_measure(band)) {
            save();
        }
        return;
    }
    for (int w = 0; w < windows(band); w++) {
        const uint32_t khz = CL_BAND[band].lo_khz + 5000 + 10000 * (uint32_t)w;
        step(w, windows(band));
        memset(s_spec, 0, sizeof s_spec);
        if (!tune(khz, 16)) {
            return;
        }
        aim(0, 1);
        for (int i = 0; i < 12; i++) {
            if (!fetch()) {
                return;
            }
            aim((i + 1) * 53000, 1);
            cl_sync_spectrum(s_iq, s_spec, 64);
        }
        spectrum_put(band, khz, 12);
        hold();
        release(true);
    }
    hold();
    s_st.spec_ok[band] = true;
    release(true);
    save();
}

static void read_all(void)
{
    int count = 0;
    int done = 0;
    for (int i = 0; i < s_st.count; i++) {
        count += !s_st.cells[i].complete;
    }
    static const uint8_t RATES[3] = {0, 16, 40}; /* the LR2021's first */
    for (int r = 0; r < 3; r++) {
        for (int i = 0; i < s_st.count; i++) {
            cl_cell_t *c = &s_st.cells[i];
            if (c->complete || rate_of(c) != RATES[r]) {
                continue;
            }
            hold();
            s_st.all = true;
            s_st.all_done = done++;
            s_st.all_count = count;
            release(true);
            if (cl_by_lora(c)) {
                cl_beacon_t b;
                lora_read(c, &b);
            } else {
                cell_read(c, READ_WHOLE);
            }
            if (gone() || s_st.err != CL_OK || !(cl_by_lora(c) || s_air.s)) {
                return;
            }
            if (!c->weak) {
                hold();
                renew(c);
                release(false);
            }
        }
    }
    save();
}

/* ---- the task ---- */

static void serve(const request_t *r)
{
    hold();
    s_st.job = r->job;
    s_st.err = CL_OK;
    s_st.step = s_st.steps = 0;
    s_st.all = s_st.naming = false;
    s_st.cell = r->arg;
    s_st.history_count = 0;
    release(true);
    switch (r->job) {
    case CL_SCAN:
        scan((unsigned)r->arg, r->again);
        break;
    case CL_READ:
        if (r->arg < 0) {
            read_all();
        } else if (r->arg < s_st.count) {
            cl_cell_t *c = &s_st.cells[r->arg];
            if (cl_by_lora(c)) {
                lora_open(c, r->again);
                break;
            }
            bool found = false;
            if (r->again || !c->complete) {
                found = cell_read(c, READ_WHOLE);
                if (!gone() && s_air.s) {
                    save();
                }
            }
            if (!gone() && s_st.err == CL_OK) {
                hold();
                s_st.job = CL_WATCH;
                release(true);
                cell_watch(c, found);
            }
        }
        break;
    case CL_SPECTRUM:
        measure(r->arg);
        break;
    default:
        break;
    }
    if (!gone()) {
        hold();
        s_st.job = CL_IDLE;
        s_st.all = s_st.naming = false;
        release(true);
    }
}

/* The search's second lane runs beside the screen's task, below it. */
static void (*volatile s_lane)(int lane);
static void helper(void *arg)
{
    (void)arg;
    for (;;) {
        xSemaphoreTake(s_work, portMAX_DELAY);
        if (!s_lane) {
            break;
        }
        s_lane(1);
        xSemaphoreGive(s_worked);
    }
    xSemaphoreGive(s_worked);
    vTaskDelete(NULL);
}
static void both(void (*fn)(int lane))
{
    s_lane = fn;
    xSemaphoreGive(s_work);
    fn(0);
    xSemaphoreTake(s_worked, portMAX_DELAY);
}
static void elsewhere(void (*fn)(int lane))
{
    if (!cl_sync_both) {
        fn(1);
        return;
    }
    s_lane = fn;
    xSemaphoreGive(s_work);
    xSemaphoreTake(s_worked, portMAX_DELAY);
}

static void task(void *arg)
{
    (void)arg;
    int64_t idle_us = esp_timer_get_time();
    s_mine = 0;
    while (!s_stop) {
        if (s_seq != s_mine) {
            hold();
            const request_t r = s_req;
            s_mine = s_seq;
            release(false);
            serve(&r);
            idle_us = esp_timer_get_time();
        }
        /* The radio goes back to the others once nobody has asked for a while. */
        if (s_air.s && esp_timer_get_time() - idle_us > 5000000) {
            radio_off();
        }
        if (esp_timer_get_time() - idle_us > 5000000) {
            cl_g_close();
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    radio_off();
    cl_g_close();
    if (cl_sync_both) {
        s_lane = NULL;
        xSemaphoreGive(s_work);
        xSemaphoreTake(s_worked, portMAX_DELAY);
    }
    xSemaphoreGive(s_done);
    vTaskDelete(NULL);
}

bool cl_air_start(void)
{
    memset(&s_st, 0, sizeof s_st);
    s_air.s = NULL;
    s_air.index = -1;
    s_stop = false;
    s_seq = 0;
    s_ppm = 0;
    s_ppm_known = false;
    s_ppm_n = 0;
    cl_g_init(gone);
    s_st.has_2g = cl_g_here();
    for (int i = 0; i < os_rf_count(); i++) {
        os_rf_info_t f = {.size = sizeof f};
        s_st.has_4g |= os_rf_info(i, &f) && f.chip == OS_RF_CHIP_C6;
    }
    s_lock = xSemaphoreCreateMutex();
    s_done = xSemaphoreCreateBinary();
    s_work = xSemaphoreCreateBinary();
    s_worked = xSemaphoreCreateBinary();
    if (!s_lock || !s_done || !s_work || !s_worked) {
        s_st.err = CL_NO_MEMORY;
        return false;
    }
    load();
    /* Without the second one the search is slower, no more. */
    cl_sync_both = xTaskCreatePinnedToCore(helper, "cells2", 6144, NULL, 1, NULL, 0) == pdPASS ? both : NULL;
    s_running = xTaskCreatePinnedToCore(task, "cells", 10240, NULL, 2, NULL, 1) == pdPASS;
    if (!s_running) {
        s_st.err = CL_NO_MEMORY;
        if (cl_sync_both) {
            s_lane = NULL;
            xSemaphoreGive(s_work);
            xSemaphoreTake(s_worked, portMAX_DELAY);
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
    s_gen++;
    return s_running;
}
void cl_air_stop(void)
{
    if (s_running) {
        s_stop = true;
        xSemaphoreTake(s_done, portMAX_DELAY);
        vTaskDelay(pdMS_TO_TICKS(20)); /* it gives that just before it ends */
        s_running = false;
    }
    if (s_lock) {
        vSemaphoreDelete(s_lock);
    }
    if (s_done) {
        vSemaphoreDelete(s_done);
    }
    if (s_work) {
        vSemaphoreDelete(s_work);
    }
    if (s_worked) {
        vSemaphoreDelete(s_worked);
    }
    s_lock = s_done = s_work = s_worked = NULL;
}
static void ask(cl_job_t job, int arg, bool again)
{
    if (!s_running) {
        return;
    }
    hold();
    s_req = (request_t){job, arg, again};
    /* Shown at once: the task may be in the middle of something. */
    s_st.job = job;
    s_st.cell = arg;
    s_st.err = CL_OK;
    s_st.step = s_st.steps = 0;
    s_st.all = job == CL_READ && arg < 0;
    s_st.since_us = esp_timer_get_time();
    s_seq++;
    release(true);
}
void cl_air_scan(unsigned want)
{
    const unsigned all = (s_st.has_2g ? CL_WANT_2G | CL_WANT_IOT : 0) | (s_st.has_4g ? CL_WANT_WIDE : 0);
    ask(CL_SCAN, (int)(want & all ? want & all : all), false);
}
void cl_air_open(int cell, bool again)
{
    ask(CL_READ, cell, again);
}
void cl_air_read_all(void)
{
    ask(CL_READ, -1, false);
}
void cl_air_spectrum(int band)
{
    ask(CL_SPECTRUM, band, false);
}
void cl_air_resume(void)
{
    /* A search it stopped had the LR2021's part behind it: that is another radio's. */
    ask(s_req.job, s_req.arg, s_req.job == CL_SCAN || s_req.again);
}
void cl_air_idle(void)
{
    ask(CL_IDLE, 0, false);
}
uint32_t cl_air_gen(void)
{
    return s_gen;
}
void cl_air_copy(cl_state_t *out)
{
    if (!s_lock) {
        *out = s_st;
        return;
    }
    hold();
    memcpy(out, &s_st, sizeof *out);
    release(false);
}

int cl_tech(const cl_cell_t *c)
{
    if (c->iot) {
        return CL_IOT;
    }
    if (c->gsm) {
        return 2;
    }
    return c->nr ? 5 : 4;
}
int cl_band_step(int band)
{
    if (band == CL_BAND_IOT) {
        return CL_N_KHZ;
    }
    return band == CL_BAND_2G ? CL_G_KHZ : CL_SPEC_KHZ;
}

bool cl_cell_span(const cl_cell_t *c, uint32_t *centre_khz, uint32_t *width_khz)
{
    if (c->gsm) {
        *centre_khz = c->khz;
        *width_khz = CL_G_KHZ;
        return true;
    }
    if (c->iot) {
        *centre_khz = c->khz;
        *width_khz = 180;
        return true;
    }
    if (!c->nr) {
        *centre_khz = c->khz;
        *width_khz = c->nrb == 6 ? 1400 : c->nrb * 200u;
        return c->nrb;
    }
    if (!c->info.carrier_rb) {
        return false;
    }
    /* Point A lies under the synchronisation block's lowest common block by
     * the offset SIB1 gives (TS 38.211 4.4.4.2). */
    const uint32_t a = c->khz - 1800 - 15u * c->kssb - 180u * c->info.point_a;
    const uint32_t rb = 12u * c->info.carrier_scs;
    *centre_khz = a + rb * c->info.carrier_off + rb * c->info.carrier_rb / 2;
    /* TS 38.101-1 table 5.3.2-1, 15 and 30 kHz */
    static const struct {
        uint16_t rb, mhz;
    } W15[] = {{25, 5}, {52, 10}, {79, 15}, {106, 20}, {133, 25}, {160, 30}, {216, 40}, {270, 50}},
      W30[] = {{11, 5}, {24, 10}, {38, 15}, {51, 20}, {65, 25}, {78, 30}, {106, 40}, {133, 50}, {162, 60},
          {217, 80}, {245, 90}, {273, 100}};
    const bool wide = c->info.carrier_scs == 30;
    *width_khz = rb * c->info.carrier_rb;
    for (unsigned i = 0; i < (wide ? sizeof W30 / sizeof W30[0] : sizeof W15 / sizeof W15[0]); i++) {
        if ((wide ? W30 : W15)[i].rb == c->info.carrier_rb) {
            *width_khz = (wide ? W30 : W15)[i].mhz * 1000u;
        }
    }
    return true;
}
