/*
 * The Cell Scanner's receiver against invented cells: network 001-01 and
 * others that do not exist, sampled by a fake co-processor whose clock runs
 * off by a known amount. What it must find is what cells_air.c was told to
 * send, never what the decoder said.
 */
#include <assert.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cells_air.h"

/* The receiver itself: the test calls the parts its task would. */
#include "cl_air.c"

static double s_fast = 1.9e-6; /* the fake's clock and tuning */

/* ---- the fake co-processor ---- */

static air_cell_t s_cell[8];
static int s_cells;
static float s_noise = 1.5f;
static int64_t s_now; /* us, the P4's */
static uint32_t s_freq, s_rate, s_every;
/* The system's radio task (components/os_rf iq_task): it serves a request
 * only between bursts, blocks until the time of the one it is on, and stops
 * while the app holds every slot. */
#define READOUT 40000 /* us a burst takes over the link */
#define HICCUP  110000 /* and what one in 29 takes more */
static struct {
    double tick; /* the burst's trigger, ticks that do not wrap */
    int64_t ready;
    uint32_t freq;
    bool asked;
} s_slot[8];
static int s_slots, s_used;
static int64_t s_task; /* when it is next free */
static double s_due;   /* the timed burst it will take */
static bool s_timed;
static int s_think = 300000; /* us the app works on each burst it asked for */
static int s_opens, s_bursts;
static os_rf_err_t s_open_err;
static int s_deaf; /* sessions to come that end before their first burst */
static bool s_dead;

bool os_rf_wifi_on(void)
{
    return true;
}
int64_t esp_timer_get_time(void)
{
    return s_now;
}
void vTaskDelay(uint32_t ticks)
{
    /* The receiver yields one tick after each burst it wanted. */
    s_now += ticks == 1 ? 1000 + s_think : (int64_t)ticks * 1000;
}
static double ticks_at(int64_t us)
{
    return (double)us * 16.0 * (1 + s_fast);
}
static void radio_task(void)
{
    while (s_task <= s_now && s_used < s_slots) {
        const double now = floor(ticks_at(s_task));
        if (s_timed && s_due < now + 80000) { /* gone by: lost */
            while (s_every && s_due < now + 80000) {
                s_due += s_every;
            }
            s_timed = s_every != 0;
            s_task += 5000;
            continue;
        }
        const double at = s_timed ? s_due : now;
        static unsigned taken;
        s_task = (int64_t)(at / 16 / (1 + s_fast)) + READOUT + (++taken % 29 == 5 ? HICCUP : 0);
        s_slot[s_used].tick = at;
        s_slot[s_used].ready = s_task;
        s_slot[s_used].freq = s_freq;
        s_slot[s_used++].asked = s_timed;
        s_timed = s_every != 0;
        s_due = at + s_every;
    }
    if (s_task < s_now) {
        s_task = s_now;
    }
}
int os_rf_count(void)
{
    return 1;
}
bool os_rf_info(int i, os_rf_info_t *f)
{
    f->chip = OS_RF_CHIP_C6;
    f->modes = OS_RF_IQ;
    f->iq_samples_max = CL_BURST;
    return i == 0;
}
os_rf_err_t os_rf_open(int i, const os_rf_cfg_t *c, os_rf_session_t **out)
{
    (void)i;
    if (s_open_err != OS_RF_OK) {
        return s_open_err;
    }
    s_opens++;
    s_dead = s_deaf > 0;
    s_deaf -= s_dead;
    s_now += 2000000;
    s_freq = c->freq_hz;
    s_rate = c->iq_rate_hz;
    s_every = c->iq_period_ticks;
    s_slots = c->ring_bytes ? (int)(c->ring_bytes / (CL_BURST * 4)) : 4;
    s_used = 0;
    s_timed = false;
    s_task = s_now;
    *out = (os_rf_session_t *)&s_cell;
    return OS_RF_OK;
}
os_rf_err_t os_rf_tune(os_rf_session_t *s, uint32_t hz)
{
    (void)s;
    radio_task();
    s_freq = hz;
    return OS_RF_OK;
}
os_rf_err_t os_rf_iq_at(os_rf_session_t *s, uint32_t t)
{
    (void)s;
    radio_task();
    const double now = floor(ticks_at(s_now));
    s_due = now + (int32_t)(t - (uint32_t)fmod(now, 4294967296.0));
    s_timed = true;
    return OS_RF_OK;
}
void os_rf_close(os_rf_session_t *s)
{
    (void)s;
}
static float noise(void)
{
    float v = 0;
    for (int i = 0; i < 6; i++) {
        v += (float)rand() / (float)RAND_MAX - 0.5f;
    }
    return v * 1.414f;
}
bool os_rf_read(os_rf_session_t *s, os_rf_rec_t *r, void *buf, size_t cap, uint32_t ms)
{
    (void)s;
    assert(cap == CL_BURST * 4);
    if (s_dead) {
        r->type = OS_RF_REC_STOPPED;
        r->status = OS_RF_E_FAILED;
        return true;
    }
    radio_task();
    if (!s_used || s_slot[0].ready > s_now + ms * 1000LL) {
        s_now += ms * 1000LL;
        return false;
    }
    if (s_slot[0].ready > s_now) {
        s_now = s_slot[0].ready;
    }
    const double tick = s_slot[0].tick;
    r->t_us = s_slot[0].ready;
    const uint32_t freq = s_slot[0].freq;
    const bool asked = s_slot[0].asked;
    memmove(s_slot, s_slot + 1, sizeof s_slot - sizeof s_slot[0]);
    s_used--;
    r->type = OS_RF_REC_IQ;
    r->bytes = CL_BURST * 4;
    r->iq_t = (uint32_t)fmod(tick, 4294967296.0);
    if (!asked) { /* nobody should look into these */
        memset(buf, 0x55, cap);
        return true;
    }
    static float x[2 * CL_BURST];
    for (int i = 0; i < 2 * CL_BURST; i++) {
        x[i] = noise() * s_noise + 20;
    }
    const double t = (tick + DELAY) / 16e6;
    for (int i = 0; i < s_cells; i++) {
        const double half = s_rate / 2 + (s_cell[i].nr ? 0.0 : s_cell[i].nrb * 90e3);
        if (fabs(s_cell[i].hz - freq) < half) {
            air_add(&s_cell[i], x, CL_BURST, (int)(s_rate / 1000000), freq, t, s_fast);
        }
    }
    for (int i = 0; i < 2 * CL_BURST; i++) {
        ((int16_t *)buf)[i] = (int16_t)lrintf(fmaxf(-512, fminf(511, x[i])));
    }
    s_bursts++;
    return true;
}
static uint8_t s_file[sizeof(saved_t)];
static size_t s_file_len;
bool os_appdata_write(const char *name, const void *d, size_t n)
{
    (void)name;
    assert(n <= sizeof s_file);
    memcpy(s_file, d, n);
    s_file_len = n;
    return true;
}
int os_appdata_read(const char *name, void *out, size_t max)
{
    (void)name;
    if (!s_file_len || s_file_len > max) {
        return -1;
    }
    memcpy(out, s_file, s_file_len);
    return (int)s_file_len;
}

/* ---- the messages: TS 36.331 and TS 38.331, written field by field ---- */

static void plmn_put(air_msg_t *m, int mcc, int mnc)
{
    air_put(m, 1, 1);
    air_put(m, (uint32_t)(mcc / 100), 4);
    air_put(m, (uint32_t)(mcc / 10 % 10), 4);
    air_put(m, (uint32_t)(mcc % 10), 4);
    air_put(m, 0, 1); /* two digits */
    air_put(m, (uint32_t)(mnc / 10), 4);
    air_put(m, (uint32_t)(mnc % 10), 4);
}
static void lte_sib1_put(air_msg_t *m, int mnc, uint32_t tac, uint32_t id, int band)
{
    m->period = 2;
    m->first = 5;
    air_put(m, 1, 2);
    air_put(m, 0, 3 + 1); /* nothing optional */
    air_put(m, 1, 3);     /* two networks */
    plmn_put(m, 1, mnc);
    air_put(m, 1, 1);
    air_put(m, 0, 1); /* the second one's country is the first's */
    air_put(m, 0, 1);
    air_put(m, 0, 4);
    air_put(m, 2, 4);
    air_put(m, 0, 1);
    air_put(m, tac, 16);
    air_put(m, id, 28);
    air_put(m, 1, 1); /* not barred */
    air_put(m, 0, 2);
    air_put(m, 0, 1);
    air_put(m, 10, 6);
    air_put(m, (uint32_t)band - 1, 6);
    air_put(m, 1, 5); /* two messages: SIB2 and SIB3 every 16 frames, SIB5 to 7 every 32 */
    air_put(m, 1, 3);
    air_put(m, 1, 5);
    air_put(m, 0, 5);
    air_put(m, 2, 3);
    air_put(m, 3, 5);
    air_put(m, 2, 5);
    air_put(m, 3, 5);
    air_put(m, 4, 5);
    air_put(m, 3, 3); /* windows of 10 */
    air_put(m, 5, 5);
}
static void sib2_put(air_msg_t *m)
{
    air_put(m, 0, 4); /* SystemInformation, two in it */
    air_put(m, 1, 5);
    air_put(m, 0, 1 + 4); /* SIB2 */
    air_put(m, 1, 1);     /* with additions */
    air_put(m, 0, 2);
    air_put(m, 0, 2 + 1 + 4); /* RACH, no group A */
    air_put(m, 0, 30);
    air_put(m, 0, 24); /* the rest of RACH to PRACH: 54 bits */
    air_put(m, 60 + 15, 7); /* 15 dBm */
    air_put(m, 0, 2 + 21 + 23);
    air_put(m, 0, 1);  /* no sounding */
    air_put(m, 0, 30); /* power, prefix */
    air_put(m, 0, 1 + 18);
    air_put(m, 0, 2 + 5 + 3);
    air_put(m, 0, 1); /* additions: up to 64, the tenth there */
    air_put(m, 9, 6);
    air_put(m, 1, 10);
    air_put(m, 1, 8); /* one octet: 5G on the first network's offer only */
    air_put(m, 1, 1);
    air_put(m, 1, 3);
    air_put(m, 1, 1);
    air_put(m, 0, 1);
    air_put(m, 0, 2);
    air_put(m, 1, 1 + 4); /* SIB3 */
    air_put(m, 0, 2 + 4 + 1 + 8 + 4 + 6 + 6);
}
static void sib567_put(air_msg_t *m)
{
    air_put(m, 0, 4);
    air_put(m, 2, 5);
    air_put(m, 3, 5); /* SIB5 */
    air_put(m, 0, 1);
    air_put(m, 1, 3);
    air_put(m, 2, 7); /* EARFCN 1300, with a cell named */
    air_put(m, 1300, 16);
    air_put(m, 0, 6 + 3 + 10 + 4 + 2);
    air_put(m, 0, 4);
    air_put(m, 321, 9);
    air_put(m, 15, 5);
    air_put(m, 0, 7); /* EARFCN 6300 */
    air_put(m, 6300, 16);
    air_put(m, 0, 6 + 3 + 10 + 4 + 2);
    air_put(m, 4, 5); /* SIB6: UARFCN 10700 */
    air_put(m, 0, 1);
    air_put(m, 4, 3);
    air_put(m, 0, 4);
    air_put(m, 0, 2);
    air_put(m, 10700, 14);
    air_put(m, 0, 28);
    air_put(m, 0, 3);
    air_put(m, 5, 5); /* SIB7: channels 10 and 20 to 24 by twos, 1800 band */
    air_put(m, 0, 1);
    air_put(m, 1, 2);
    air_put(m, 0, 3);
    air_put(m, 0, 4);
    air_put(m, 0, 1);
    air_put(m, 10, 10);
    air_put(m, 0, 1);
    air_put(m, 0, 2);
    air_put(m, 3, 5);
    air_put(m, 20, 10);
    air_put(m, 22, 10);
    air_put(m, 24, 10);
    air_put(m, 0, 2);
    air_put(m, 0, 24);
}
static void lte_cell(int pci, double mhz, int nrb, int ports, float gain, int mnc, int band)
{
    air_cell_t *c = &s_cell[s_cells++];
    *c = (air_cell_t){.pci = pci,
        .hz = mhz * 1e6,
        .t0 = 0.0123 * s_cells,
        .gain = gain,
        .nrb = nrb,
        .ports = ports,
        .msgs = 3};
    lte_sib1_put(&c->msg[0], mnc, 0x1234, 0x0abcd00u + (uint32_t)pci, band);
    sib2_put(&c->msg[1]);
    c->msg[1].period = 16;
    c->msg[1].first = 3;
    sib567_put(&c->msg[2]);
    c->msg[2].period = 32;
    c->msg[2].first = 10 + 6;
    c->msg[2].compact = nrb == 25;
}
/* 20 MHz of band 1, 106 blocks, SIB4 and SIB5 in one message. */
static void nr_cell(int pci, double mhz, float gain)
{
    air_cell_t *c = &s_cell[s_cells++];
    *c = (air_cell_t){.nr = true,
        .pci = pci,
        .hz = mhz * 1e6,
        .t0 = 0.0457,
        .gain = gain,
        .kssb = 6,
        .coreset = 7,
        .search = 4,
        .point_a = 24,
        .msgs = 2};
    air_msg_t *m = &c->msg[0];
    m->period = 2;
    m->first = 5;
    air_put(m, 1, 2);
    air_put(m, 0x180, 11); /* the schedule and the serving cell */
    air_put(m, 0, 2);
    air_put(m, 0, 4);
    air_put(m, 2, 3); /* with an area */
    air_put(m, 0, 4);
    plmn_put(m, 1, 1);
    air_put(m, 0x00beef, 24);
    air_put(m, 0x1, 4);
    air_put(m, 0x23456789, 32);
    air_put(m, 0, 1);
    air_put(m, 0, 4); /* the schedule: one message */
    air_put(m, 0, 5);
    air_put(m, 0, 1);
    air_put(m, 1, 3); /* every 16 frames */
    air_put(m, 1, 5);
    air_put(m, 0, 2 + 1);
    air_put(m, 2, 4);
    air_put(m, 0, 2 + 1);
    air_put(m, 3, 4);
    air_put(m, 1, 4); /* windows of 10 slots */
    air_put(m, 0, 5 + 1);
    air_put(m, 0, 3); /* a band */
    air_put(m, 2, 2);
    air_put(m, 0, 10);
    air_put(m, (uint32_t)c->point_a, 12);
    air_put(m, 0, 3);
    air_put(m, 0, 1 + 12);
    air_put(m, 0, 3);
    air_put(m, 105, 9);
    air_put(m, 3, 3); /* PDCCH and PDSCH */
    air_put(m, 0, 1 + 16 + 3);
    air_put(m, 1, 1);
    air_put(m, 0x04, 9); /* only the other messages' search space: 0, SIB1's */
    air_put(m, 0, 6);
    air_put(m, 1, 1);
    air_put(m, 1, 2);
    air_put(m, 0, 4); /* one entry: from symbol 2, 12 long */
    air_put(m, 0, 2);
    air_put(m, (14 - 12 + 1) * 14 + 13 - 2, 7);
    m = &c->msg[1];
    m->period = 16;
    m->first = 5;
    air_put(m, 0, 5);
    air_put(m, 1, 5);
    air_put(m, 2, 4); /* SIB4: 3610.56 MHz, with a cell named */
    air_put(m, 0, 2);
    air_put(m, 0, 3);
    air_put(m, 0, 1);
    air_put(m, 2, 17);
    air_put(m, 640704, 22);
    air_put(m, 0, 3 + 1 + 6 + 3 + 10);
    air_put(m, 0, 4);
    air_put(m, 0, 4);
    air_put(m, 700, 10);
    air_put(m, 0, 5);
    air_put(m, 3, 4); /* SIB5: EARFCN 6300 */
    air_put(m, 0, 1);
    air_put(m, 4, 3);
    air_put(m, 0, 3);
    air_put(m, 0, 6);
    air_put(m, 6300, 18);
    air_put(m, 0, 4 + 27);
    air_put(m, 0, 3);
}

static void begin(void)
{
    s_mine = s_seq;
    s_st.err = CL_OK;
}
static cl_cell_t *get(bool nr, int pci)
{
    for (int i = 0; i < s_st.count; i++) {
        if (s_st.cells[i].nr == nr && s_st.cells[i].pci == pci) {
            return &s_st.cells[i];
        }
    }
    return NULL;
}
static const cl_nb_t *near(const cl_cell_t *c, int tech, uint32_t khz)
{
    for (int i = 0; i < c->info.nb_count; i++) {
        if (c->info.nb[i].tech == tech && c->info.nb[i].khz == khz) {
            return &c->info.nb[i];
        }
    }
    return NULL;
}
static void check_lte(const cl_cell_t *c, int nrb, int ports, int mnc)
{
    assert(c && c->nrb == nrb && c->ports == ports);
    const cl_info_t *o = &c->info;
    assert(o->sib1 && o->plmn_count == 2 && o->plmn[0].mcc == 1 && o->plmn[0].mnc == mnc);
    assert(o->plmn[1].mcc == 1 && o->plmn[1].mnc == 2 && !o->barred);
    assert(o->tac == 0x1234 && o->cell_id == 0x0abcd00u + c->pci);
    assert(o->si_count == 2 && o->si_window == 10 && o->si[1].period == 32);
}

#define SECTION(name, expr)                                                                                  \
    if (argc < 2 || !strcmp(argv[1], name)) {                                                                \
        s_cells = 0;                                                                                         \
        srand(5);                                                                                            \
        cl_air_start();                                                                                      \
        begin();                                                                                             \
        expr;                                                                                                \
        radio_off();                                                                                         \
        printf(                                                                                              \
            "cells %s: ok (%d bursts, %d sessions, %.0f s of air)\n", name, s_bursts, s_opens, s_now / 1e6); \
        s_bursts = s_opens = 0;                                                                              \
        s_now = s_task = 0;                                                                                  \
    }

/* The search's second lane as a thread, as the board's other core runs it. */
static void (*s_half)(int lane);
static int s_halves;
static void *half(void *arg)
{
    (void)arg;
    s_half(1);
    return NULL;
}
static void two_threads(void (*fn)(int lane))
{
    pthread_t t;
    s_half = fn;
    s_halves++;
    assert(!pthread_create(&t, NULL, half, NULL));
    fn(0);
    assert(!pthread_join(t, NULL));
}
static void test_scan(void)
{
    cl_sync_both = two_threads;
    lte_cell(277, 2115.0, 50, 2, 1.2f, 1, 1);
    lte_cell(83, 2132.5, 25, 1, 1.5f, 3, 1);
    lte_cell(400, 1865.0, 25, 4, 1.5f, 1, 3);
    nr_cell(437, 2151.65, 1.2f);
    scan(CL_WANT_WIDE, false);
    assert(s_st.err == CL_OK && s_st.scanned && s_st.count == 4 && s_halves);
    assert(fabsf(s_ppm + 1.9f) < 0.4f);
    check_lte(get(false, 277), 50, 2, 1);
    check_lte(get(false, 83), 25, 1, 3);
    check_lte(get(false, 400), 25, 4, 1);
    assert(
        get(false, 277)->khz == 2115000 && get(false, 83)->khz == 2132500 && get(true, 437)->khz == 2151650);
    assert(get(true, 437)->info.sib1 && get(true, 437)->info.cell_id == 0x123456789u);
    /* What was found is there the next time. */
    const int count = s_st.count;
    cl_air_start();
    assert(s_st.scanned && s_st.count == count && fabsf(s_ppm + 1.9f) < 0.4f);
}
/* What a search does not look for stays, as old; what it does is found anew. */
static void test_kept(void)
{
    lte_cell(277, 2115.0, 50, 2, 1.2f, 1, 1);
    s_st.count = 3;
    s_st.cells[0] = (cl_cell_t){.gsm = true, .khz = 935000, .pci = 9, .seen = 5};
    s_st.cells[1] = (cl_cell_t){.pci = 11, .khz = 1865000};
    s_st.cells[2] = (cl_cell_t){.iot = true, .khz = 801000, .pci = 12, .seen = 6};
    scan(CL_WANT_WIDE, false);
    assert(s_st.err == CL_OK && s_st.scanned && s_st.count == 3);
    assert(s_st.cells[0].gsm && s_st.cells[0].old && s_st.cells[0].seen == 5);
    assert(s_st.cells[1].iot && s_st.cells[1].old && s_st.cells[1].seen == 6);
    assert(s_st.cells[2].khz == 2115000 && !s_st.cells[2].old && s_st.cells[2].seen == os_time_now());
    /* A full list gives an old one's place, and no other's. */
    s_st.count = CL_CELLS_MAX;
    assert(place() == &s_st.cells[0]);
    s_st.cells[0].old = s_st.cells[1].old = false;
    assert(!place());
}
/* Only what the board receives is looked for, and all of it when that is none. */
static void test_want(void)
{
    static const struct {
        bool lora, wide;
        unsigned want, asked;
    } CASE[] = {{true, true, CL_WANT_IOT, CL_WANT_IOT}, {true, true, 7, 7}, {true, true, 0, 7},
        {true, false, 7, CL_WANT_2G | CL_WANT_IOT}, {true, false, CL_WANT_WIDE, CL_WANT_2G | CL_WANT_IOT},
        {false, true, CL_WANT_2G, CL_WANT_WIDE}};
    s_running = true;
    for (unsigned i = 0; i < sizeof CASE / sizeof *CASE; i++) {
        s_st.has_2g = CASE[i].lora;
        s_st.has_4g = CASE[i].wide;
        cl_air_scan(CASE[i].want);
        assert(s_req.job == CL_SCAN && (unsigned)s_req.arg == CASE[i].asked && !s_req.again);
        cl_air_resume(); /* the same, from where the Wi-Fi stopped it */
        assert(s_req.job == CL_SCAN && (unsigned)s_req.arg == CASE[i].asked && s_req.again);
    }
    s_running = false;
}
/* A crystal further off than the search reaches: found first, and quickly.
 * Kept from another board, `kept`, it is found again. */
static void test_drift(double fast, float kept)
{
    s_fast = fast;
    s_ppm = kept;
    s_ppm_known = kept != 0;
    lte_cell(277, 2115.0, 50, 2, 1.2f, 1, 1);
    lte_cell(400, 1865.0, 25, 4, 1.5f, 1, 3);
    scan(CL_WANT_WIDE, false);
    assert(s_st.err == CL_OK && s_st.scanned && s_st.count == 2);
    assert(fabs(s_ppm + fast * 1e6) < 0.6);
    check_lte(get(false, 277), 50, 2, 1);
    check_lte(get(false, 400), 25, 4, 1);
}
static void test_lte(int nrb, int ports)
{
    lte_cell(150 + nrb, 1865.0, nrb, ports, 1.5f, 7, 3);
    s_ppm = -1.8f;
    s_ppm_known = true;
    s_st.count = 1;
    s_st.cells[0] = (cl_cell_t){.pci = (uint16_t)(150 + nrb), .khz = 1865000};
    const bool ok = cell_read(&s_st.cells[0], READ_WHOLE);
    const cl_cell_t *c = &s_st.cells[0];
    assert(ok && c->complete && !c->weak);
    check_lte(c, nrb, ports, 7);
    assert(c->info.has_power && c->info.ref_power == 15 && c->info.plmn[0].five_g && !c->info.plmn[1].five_g);
    assert(c->info.nb_count == 4);
    assert(near(c, 4, 1815000) && near(c, 4, 1815000)->band == 3 && near(c, 4, 1815000)->pci[0] == 321);
    assert(near(c, 4, 806000) && near(c, 4, 806000)->band == 20);
    assert(near(c, 3, 2140000) && near(c, 3, 2140000)->band == 1);
    const cl_nb_t *g = near(c, 2, 937000);
    assert(g && g->khz_top == 939800 && g->channels == 4 && g->band == 900);
    uint32_t at, wide;
    assert(cl_cell_span(c, &at, &wide) && at == 1865000 && wide == (uint32_t)nrb * 200);
}
static void test_nr(void)
{
    nr_cell(437, 2151.65, 1.5f);
    s_ppm = -2;
    s_ppm_known = true;
    s_st.count = 1;
    s_st.cells[0] = (cl_cell_t){.nr = true, .pci = 437, .khz = 2151650};
    const bool ok = cell_read(&s_st.cells[0], READ_WHOLE);
    const cl_cell_t *c = &s_st.cells[0];
    assert(ok && c->complete);
    assert(c->info.plmn[0].mcc == 1 && c->info.plmn[0].mnc == 1 && c->info.tac == 0xbeef);
    assert(c->info.cell_id == 0x123456789u && c->info.band == 1 && c->info.carrier_rb == 106);
    assert(near(c, 5, 3610560) && near(c, 5, 3610560)->band == 78 && near(c, 5, 3610560)->pci[0] == 700);
    assert(near(c, 4, 806000));
    uint32_t at, wide;
    assert(cl_cell_span(c, &at, &wide) && wide == 20000);
    /* Point A: 24 blocks and k_SSB under the block; 106 blocks from there. */
    assert(at == 2151650 - 1800 - 90 - 24 * 180 + 106 * 90);
}
/* Nothing there: nothing found, nothing invented. */
static void test_empty(void)
{
    float floor_db = 99;
    assert(window(0, 1865000, &floor_db) && window(0, 1875000, &floor_db) && s_st.count == 0);
}
/* A cell that is gone, or too far, is said to be weak and not made up. */
static void test_weak(void)
{
    s_st.count = 1;
    s_st.cells[0] = (cl_cell_t){.pci = 77, .khz = 1865000, .nrb = 50, .ports = 2};
    assert(!cell_read(&s_st.cells[0], READ_WHOLE) && s_st.cells[0].weak && !s_st.cells[0].info.sib1);
    radio_off();
    s_open_err = OS_RF_E_BUSY;
    assert(!cell_read(&s_st.cells[0], READ_WHOLE) && s_st.err == CL_WIFI_ON);
    s_open_err = OS_RF_OK;
}
/* A few wrong readings of the clock do not move it, first or not. */
static void test_clock(void)
{
    static const float SEEN[] = {-4.9f, -1.9f, -2.2f, 1.1f, -1.8f, -1.6f, -2, -5, -1.9f, -2.1f, 3, -1.8f};
    for (unsigned i = 0; i < sizeof SEEN / sizeof *SEEN; i++) {
        const cl_hit_t h = {.pss = 0.6f, .sss = 0.5f, .cfo = SEEN[i] * 2000};
        clock_seen(&h, 2e9, 0);
        assert(i < 2 || fabsf(s_ppm + 1.9f) < 0.35f);
    }
    save();
    cl_air_start();
    assert(s_ppm_known && fabsf(s_ppm + 1.9f) < 0.35f);
    const cl_hit_t faint = {.pss = 0.3f, .sss = 0.5f, .cfo = 9000};
    clock_seen(&faint, 2e9, 0);
    assert(fabsf(s_ppm + 1.9f) < 0.35f);
}
/* A co-processor that does not answer is asked again, a few times. */
static void test_deaf(void)
{
    s_st.err = CL_OK;
    s_deaf = 2;
    assert(tune(1865000, 16) && s_st.err == CL_OK && s_opens == 3);
    radio_off();
    s_deaf = 9;
    assert(!tune(1865000, 16) && s_st.err == CL_RADIO_FAILED && s_opens == 6);
}
/* Whatever arrives with a good checksum must not take the reader out of bounds. */
static void test_garbage(void)
{
    static uint8_t b[2300];
    static cl_info_t o;
    for (int k = 0; k < 100000; k++) {
        const int n = rand() % 2300;
        for (int i = 0; i < n; i++) {
            b[i] = rand() >> 7 & 1;
        }
        if (n > 3) {
            b[0] = b[2] = 0;
            b[1] = k % 4 < 2;
        }
        if (k % 50 == 0) {
            memset(&o, 0, sizeof o);
        }
        k % 4 == 0   ? cl_rrc_lte_sib1(b, n, &o)
        : k % 4 == 1 ? cl_rrc_nr_sib1(b, n, &o)
        : k % 4 == 2 ? cl_rrc_lte_si(b, n, &o)
                     : cl_rrc_nr_si(b, n, &o);
        assert(o.plmn_count <= CL_PLMN_MAX && o.nb_count <= CL_NB_MAX && o.si_count <= CL_SI_MAX);
    }
}

int main(int argc, char **argv)
{
    SECTION("garbage", test_garbage())
    SECTION("empty", test_empty())
    SECTION("weak", test_weak())
    SECTION("deaf", test_deaf())
    SECTION("clock", test_clock())
    SECTION("lte25", test_lte(25, 2))
    SECTION("lte50", test_lte(50, 1))
    SECTION("lte100", test_lte(100, 4))
    SECTION("nr", test_nr())
    SECTION("scan", test_scan())
    SECTION("kept", test_kept())
    SECTION("want", test_want())
    SECTION("slow", test_drift(-9e-6, 0))
    SECTION("fast", test_drift(9e-6, 0))
    SECTION("moved", test_drift(4e-6, 5))
    return 0;
}
