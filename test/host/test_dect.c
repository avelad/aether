/*
 * The DECT Scanner's receiver against invented bases: slots written by a
 * transmitter of its own (dect_air.c), on the standard's calendar, sampled by
 * a fake co-processor on virtual time with the real one's limits. What it
 * must say is what the bases were told to send, never what the decoder said.
 */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dect_air.h"

/* The receiver itself: the test calls the parts its task would. */
#include "dc_air.c"
#include "dc_book.h"

static unsigned long long s_rand = 88172645463325252ull;
static double uniform(void)
{
    s_rand ^= s_rand << 13;
    s_rand ^= s_rand >> 7;
    s_rand ^= s_rand << 17;
    return (double)(s_rand >> 11) / 9007199254740992.0;
}
static double normal(void)
{
    return sqrt(-2 * log(1 - uniform())) * cos(6.283185307179586 * uniform());
}
static void to_samples(const float *f, double noise, int16_t *iq)
{
    for (int i = 0; i < 2 * DC_BURST; i++) {
        const double v = f[i] + noise * normal() + (i & 1 ? -21 : 34); /* the converter's offset */
        iq[i] = (int16_t)(v > 511 ? 511 : v < -512 ? -512 : lrint(v));
    }
}

/* ---- the waveform ---- */

static void test_frames(void)
{
    static float x[2 * DC_BURST];
    static int16_t iq[2 * DC_BURST];
    /* Signal over the channel's noise in dB, carrier, place, its crystal's error */
    static const struct {
        double snr;
        int carrier;
        double at, hz;
        uint32_t rate;
    } CASE[] = {
        {30, 0, 100.3, 0, 16000000},        {30, 5, 15000, 40000, 16000000}, {20, 3, 8000.7, -50000, 16000000},
        {15, 2, 4000.5, 20000, 16000000},   {13, 4, 9000.1, -20000, 16000000}, {13, 1, 2.2, 5000, 16000000},
        {30, 9, 500.4, 50000, 40000000},    {15, 0, 9000.9, -30000, 40000000}, {30, 4, 12990, 10000, 40000000},
    };
    for (unsigned c = 0; c < sizeof CASE / sizeof CASE[0]; c++) {
        const bool narrow = CASE[c].rate == 16000000;
        const uint32_t centre = narrow ? 1893024 : 1889568;
        uint8_t a[8];
        air_a_field(3, 0x0123400000ull + c, a);
        memset(x, 0, sizeof x);
        const double off = ((double)dc_khz(CASE[c].carrier) - centre) * 1000;
        air_slot(x, DC_BURST, CASE[c].rate, CASE[c].at, off + CASE[c].hz, 60, false, a);
        /* The noise is spread over the rate, and the filter lets 1.59 MHz by. */
        to_samples(x, 60 * sqrt(CASE[c].rate / 1.59e6 / 2) * pow(10, -CASE[c].snr / 20), iq);
        dc_rx_t rx = {0};
        dc_frame_t f[4];
        float level[DC_CARRIERS];
        const int n = dc_receive(&rx, iq, centre, CASE[c].rate, f, 4, level);
        printf("  frame %u: %d found, at %+.1f, %.0f Hz, %.1f dB\n", c, n,
            n ? (double)f[0].at - CASE[c].at : 0, n ? (double)f[0].hz : 0, n ? (double)f[0].level : 0);
        assert(n == 1 && f[0].carrier == CASE[c].carrier && !memcmp(f[0].a, a, 8));
        assert(fabs(f[0].at - CASE[c].at) < CASE[c].rate / 1152000.0);
        assert(fabs(f[0].hz - CASE[c].hz) < 30000);
        assert(fabs(f[0].level - 20 * log10(60 / 512.0)) < 1.5);
        for (int k = 0; k < DC_CARRIERS; k++) {
            const bool in = !narrow || k <= 5;
            assert(in == (level[k] > DC_QUIET) && level[k] <= level[CASE[c].carrier]);
        }
    }
}
static void test_noise(void)
{
    static float x[2 * DC_BURST];
    static int16_t iq[2 * DC_BURST];
    dc_rx_t rx = {0};
    dc_frame_t f[4];
    float level[DC_CARRIERS];
    uint8_t a[8];
    for (int k = 0; k < 300; k++) {
        memset(x, 0, sizeof x);
        if (k % 3 == 1) { /* a handset's, whole and strong: not to be read */
            air_a_field(3, 0x0123456788ull, a);
            air_slot(x, DC_BURST, 16e6, 9000 * uniform(), (k % 6) * 1728e3 - 4320e3, 80, true, a);
        } else if (k % 3 == 2) { /* a base's with one bit wrong */
            air_a_field(3, 0x0123456788ull, a);
            a[k / 3 % 8] ^= (uint8_t)(1 << k % 8);
            air_slot(x, DC_BURST, 16e6, 9000 * uniform(), (k % 6) * 1728e3 - 4320e3, 80, false, a);
        }
        to_samples(x, 20, iq);
        assert(!dc_receive(&rx, iq, 1893024, RATE, f, 4, level));
    }
    memset(iq, 0, sizeof iq);
    assert(!dc_receive(&rx, iq, 1893024, RATE, f, 4, level));
}

/* ---- the messages ---- */

static dc_msg_t parse(int kind, uint64_t tail)
{
    uint8_t a[8];
    dc_msg_t m;
    air_a_field(kind, tail, a);
    assert(dc_crc(a) == (a[6] << 8 | a[7]));
    dc_parse(a, &m);
    return m;
}
static void test_messages(void)
{
    assert(parse(3, 0x0123401238ull).kind == DC_MSG_IDENTITY && parse(3, 0x0123401238ull).rfpi == 0x0123401238ull);
    assert(parse(2, 0xffffffffffull).rfpi == 0xffffffffffull);
    assert(parse(3, 0).kind == DC_MSG_OTHER);
    dc_msg_t m = parse(4, air_system(17, 9, 0x3ff));
    assert(m.kind == DC_MSG_SYSTEM && m.slot == 17 && m.carrier == 9 && m.carriers == 0x3ff);
    m = parse(4, air_system(3, 0, 0x201));
    assert(m.slot == 3 && m.carrier == 0 && m.carriers == 0x201);
    /* Bits a33, a36, a37 and a44 of -5 annex F */
    m = parse(4, air_abilities(1u << (47 - 33) | 1u << (47 - 36)));
    assert(m.kind == DC_MSG_ABILITIES && m.abilities == (DC_CAN_GAP | DC_MUST_AUTH));
    m = parse(4, air_abilities(1u << (47 - 37) | 1u << (47 - 44)));
    assert(m.abilities == (DC_CAN_CIPHER | DC_CAN_REGISTER));
    assert(parse(4, air_multiframe(12345)).kind == DC_MSG_COUNT);
    /* Pages, a call's signalling and what a handset asks for are nobody's business. */
    for (int k = 0; k < 8; k++) {
        assert(k == 2 || k == 3 || k == 4 || parse(k, 0x0123401238ull).kind == DC_MSG_OTHER);
    }
    assert(dc_class(0x0123401238ull) == DC_HOME && dc_antenna(0x0123401238ull) == 0);
    assert(dc_antenna(0x812340123dull) == 5 && dc_class(0x812340123dull) == DC_HOME); /* the E bit */
    assert(dc_class(0x1a2b25ab03ull) == DC_BUSINESS && dc_antenna(0x1a2b25ab03ull) == 3);
    assert(dc_class(0x2a2b25ab03ull) == DC_PUBLIC && dc_class(0x7000000000ull) == DC_UNKNOWN);
}

/* ---- a neighbourhood, and the fake co-processor ---- */

typedef struct {
    uint64_t rfpi;
    int carrier, slot;
    double phase; /* when its frame 0 starts, seconds */
    double fast;  /* its clock's error */
    double gain;  /* at the most sensitive setting, in counts */
    uint32_t abilities;
    double off;     /* seconds: it falls silent */
    double moves;   /* and it goes to another carrier and slot */
    double nearer;  /* somebody walks towards it from here on, 1 dB a second */
} sky_t;
static sky_t s_sky[12];
static int s_bases;

static int64_t s_now = 5000000; /* us, the P4's */
static double s_task;           /* us, when the radio task is next free */
static bool s_timed;
static uint32_t s_due;
static struct {
    double tick, start, ready;
    uint32_t hz;
} s_slot[SLOTS];
static int s_held;
static double s_zero; /* us, when the co-processor's clock read 0 */
static int s_opens, s_dies_after, s_taken, s_index;
static os_rf_err_t s_refuse;
static uint32_t s_tuned;
#define COPROC_FAST 1.9e-6

int64_t esp_timer_get_time(void)
{
    return s_now;
}
void vTaskDelay(uint32_t ticks)
{
    s_now += (int64_t)ticks * 1000;
}
int os_rf_count(void)
{
    return 1;
}
bool os_rf_info(int i, os_rf_info_t *f)
{
    f->modes = OS_RF_IQ;
    f->iq_samples_max = DC_BURST;
    return i == 0;
}
static bool s_wifi;
bool os_rf_wifi_on(void)
{
    return s_wifi;
}
os_rf_err_t os_rf_open(int i, const os_rf_cfg_t *c, os_rf_session_t **out)
{
    (void)i;
    assert(c->mode == OS_RF_IQ && c->iq_rate_hz == 16000000 && !c->iq_period_ticks);
    if (s_refuse != OS_RF_OK) {
        return s_refuse;
    }
    s_opens++;
    s_tuned = c->freq_hz;
    s_index = c->iq_gain;
    s_taken = 0;
    s_task = (double)s_now + 2e6;
    s_zero = s_task;
    s_timed = false;
    s_held = 0;
    *out = (os_rf_session_t *)&s_sky;
    return OS_RF_OK;
}
void os_rf_close(os_rf_session_t *s)
{
    (void)s;
}
os_rf_err_t os_rf_tune(os_rf_session_t *s, uint32_t hz)
{
    (void)s;
    s_tuned = hz;
    return OS_RF_OK;
}
/* What its frame n carries: an identity mostly, the information in the
 * ninth of sixteen, pages now and then. */
static void what(const sky_t *b, int64_t n, int carrier, int slot, uint8_t a[8])
{
    const int64_t multi = n / 16;
    if (n % 16 == 8) {
        if (multi % 8 == 2) {
            air_a_field(4, air_abilities(b->abilities), a);
        } else if (multi % 8 == 5) {
            air_a_field(4, air_multiframe((uint32_t)multi), a);
        } else {
            air_a_field(4, air_system(slot, carrier, 0x3ff), a);
        }
    } else if (n % 16 == 0 && multi % 3 == 0) {
        air_a_field(7, 0x1000000000ull + (uint64_t)n, a);
    } else {
        air_a_field(3, b->rfpi, a);
    }
}
static void sample(double from_us, uint32_t hz, int16_t *iq)
{
    static float x[2 * DC_BURST];
    memset(x, 0, sizeof x);
    const double from = from_us * 1e-6;
    double less = 1;
    for (int g = 0; g < GAINS; g++) {
        less = GAIN[g].index == s_index ? pow(10, GAIN[g].db / 20) : less;
    }
    for (int i = 0; i < s_bases; i++) {
        const sky_t *b = &s_sky[i];
        const bool moved = from > b->moves;
        const int carrier = moved ? (b->carrier + 6) % 10 : b->carrier;
        const int slot = moved ? (b->slot + 5) % 12 : b->slot;
        const double off = (double)dc_khz(carrier) * 1000 - hz;
        if (from > b->off || fabs(off) > 6e6) {
            continue;
        }
        const double grid = .01 * (1 + b->fast);
        const double at = b->phase + slot * grid / 24;
        for (int64_t n = (int64_t)ceil((from - .0004 - at) / grid); at + (double)n * grid < from + .00103; n++) {
            uint8_t a[8];
            what(b, n, carrier, slot, a);
            const double db = from > b->nearer ? from - b->nearer : 0;
            air_slot(x, DC_BURST, 16e6 * (1 - COPROC_FAST), (at + (double)n * grid - from) * 16e6, off,
                b->gain * less * pow(10, db / 20), false, a);
        }
    }
    to_samples(x, 20 * less + 1, iq);
}
static void burst(void)
{
    const double tick = floor((s_task - s_zero) * 16 * (1 + COPROC_FAST));
    double at = tick;
    if (s_timed) {
        const int32_t ahead = (int32_t)(s_due - (uint32_t)(int64_t)tick);
        s_timed = false;
        if (ahead < 0) { /* gone by */
            s_task += 5000;
            return;
        }
        at = tick + ahead;
    }
    const double start = s_zero + at / 16 / (1 + COPROC_FAST);
    s_task = start + 40000 + 8000 * uniform() + (uniform() < .03 ? 110000 : 0);
    s_slot[s_held].tick = at;
    s_slot[s_held].start = start;
    s_slot[s_held].hz = s_tuned;
    s_slot[s_held++].ready = s_task;
}
/* What the radio task has done by now. */
static void radio(void)
{
    while (s_held < SLOTS && s_task <= (double)s_now) {
        burst();
    }
}
os_rf_err_t os_rf_iq_at(os_rf_session_t *s, uint32_t t)
{
    (void)s;
    radio();
    s_due = t;
    s_timed = true;
    return OS_RF_OK;
}
bool os_rf_read(os_rf_session_t *s, os_rf_rec_t *r, void *buf, size_t cap, uint32_t timeout_ms)
{
    (void)s;
    if (s_dies_after && s_taken >= s_dies_after) {
        r->type = OS_RF_REC_STOPPED;
        r->status = OS_RF_E_FAILED;
        s_now += 1000;
        return true;
    }
    radio();
    while (!s_held) {
        burst();
    }
    if (s_slot[0].ready > (double)s_now + timeout_ms * 1000.0) {
        s_now += timeout_ms * 1000;
        return false;
    }
    assert(cap == DC_BURST * 4);
    sample(s_slot[0].start, s_slot[0].hz, buf);
    r->freq_hz = s_slot[0].hz;
    s_taken++;
    s_now = s_slot[0].ready > (double)s_now ? (int64_t)s_slot[0].ready : s_now;
    r->type = OS_RF_REC_IQ;
    r->bytes = DC_BURST * 4;
    r->iq_t = (uint32_t)(int64_t)s_slot[0].tick;
    r->t_us = (int64_t)s_slot[0].ready;
    if (s_held-- == SLOTS && s_task < (double)s_now) {
        s_task = (double)s_now;
    }
    memmove(s_slot, s_slot + 1, sizeof s_slot - sizeof s_slot[0]);
    return true;
}

static void begin(void)
{
    memset(&s_st, 0, sizeof s_st);
    dc_track_init(&s_st.track);
    memset(&s_air, 0, sizeof s_air);
    s_lock = (SemaphoreHandle_t)1;
    s_running = true;
    s_opens = s_dies_after = 0;
    s_refuse = OS_RF_OK;
    s_follow = 0;
    dc_air_listen(true);
}
static void run(double seconds)
{
    const int64_t end = s_now + (int64_t)(seconds * 1e6);
    while (s_now < end && s_wanted) {
        const uint32_t before = s_st.bursts;
        listen();
        if (s_st.bursts != before) {
            s_now += (int64_t)(50000 * (1 + .2 * uniform())); /* looking into it */
        }
    }
}
static double seconds(void)
{
    return (double)s_now / 1e6;
}
static int shown(void)
{
    int n = 0;
    for (int i = 0; i < DC_BASES; i++) {
        n += dc_shown(&s_st.track.base[i]);
    }
    return n;
}
static int64_t now_ticks(void)
{
    return dc_ticks(&s_st, s_now);
}
static void neighbours(int n)
{
    s_bases = n;
    for (int i = 0; i < n; i++) {
        s_sky[i] = (sky_t){.rfpi = i % 4 == 3 ? 0x1a2b200000ull + (uint64_t)i : 0x0123400008ull + 8 * (uint64_t)i,
            .carrier = i % 10,
            .slot = (5 * i + 1) % 12,
            .phase = uniform() * .01,
            .fast = (uniform() - .5) * 2e-5,
            .gain = 45 + 15 * i % 100,
            .abilities = i % 2 ? 0x4c00 : 0x4808,
            .off = 1e9,
            .moves = 1e9,
            .nearer = 1e9};
    }
}
static dc_base_t *heard(int i)
{
    return dc_find(&s_st.track, s_sky[i].rfpi);
}

static void test_search(void)
{
    neighbours(10);
    begin();
    run(60);
    printf("  search: %d of %d bases, %u bursts\n", shown(), s_bases, s_st.bursts);
    assert(shown() == s_bases);
    for (int i = 0; i < s_bases; i++) {
        const dc_base_t *b = heard(i);
        assert(b && b->carrier == s_sky[i].carrier);
        assert(fabs(b->level - 20 * log10(s_sky[i].gain / 512)) < 1.5);
        assert(!b->has_abilities || b->abilities == s_sky[i].abilities);
        assert(!b->has_system || (b->slot == s_sky[i].slot && b->carriers == 0x3ff));
        assert(dc_minute(&s_st.track, now_ticks(), b->carrier) >= b->level - 1);
    }
    /* One goes: it stays in the list, and its age says so. */
    s_sky[2].off = seconds();
    run(40);
    assert(shown() == s_bases && now_ticks() - heard(2)->last > 38 * DC_TICKS);
    assert(dc_past(heard(2), now_ticks(), 5) <= DC_QUIET);
}
static void test_follow(void)
{
    neighbours(6);
    begin();
    run(25);
    dc_base_t *b = heard(1);
    assert(b);
    dc_air_follow(b->rfpi);
    double t = seconds();
    while (!(b->has_abilities && b->has_system) && seconds() - t < 60) {
        run(.2);
    }
    printf("  follow: everything it announces in %.1f s\n", seconds() - t);
    assert(b->has_abilities && b->abilities == s_sky[1].abilities && b->slot == s_sky[1].slot);
    uint32_t before = b->frames;
    run(20);
    printf("  follow: %.1f readings a second\n", (b->frames - before) / 20.0);
    assert(b->frames - before > 60);
    for (int back = 1; back < 15; back++) {
        assert(dc_past(b, now_ticks(), back) > DC_QUIET);
    }
    /* It goes to another carrier and another slot, as they do. */
    s_sky[1].moves = seconds();
    run(1);
    t = seconds();
    before = b->frames;
    while (b->frames < before + 5 && seconds() - t < 60) {
        run(.2);
    }
    printf("  follow: found again %.1f s after it moved\n", seconds() - t);
    assert(b->frames >= before + 5 && b->carrier == (s_sky[1].carrier + 6) % 10);
}
/* Somebody walks towards a base: past what the most sensitive setting can
 * measure, the level goes on rising, and it comes back down. */
static void test_closer(void)
{
    neighbours(3);
    s_sky[0].gain = 60;
    begin();
    run(15);
    dc_air_follow(s_sky[0].rfpi);
    run(3);
    const double t = s_sky[0].nearer = seconds();
    float last = heard(0)->level;
    while (seconds() < t + 50) {
        run(5);
        const double is = 20 * log10(60 / 512.0) + seconds() - t;
        const float says = heard(0)->level;
        printf("  closer: it is %.1f, says %.1f, gain %d\n", is, (double)says, s_st.gain);
        assert(fabs(says - is) < 4 && says >= last);
        last = says;
    }
    assert(s_opens >= 3);
    s_sky[0].nearer = 1e9;
    run(20);
    assert(s_st.gain == GAIN[0].index && fabs(heard(0)->level - 20 * log10(60 / 512.0)) < 1.5);
}
static void test_session(void)
{
    neighbours(4);
    begin();
    run(20);
    assert(shown() == 4);
    s_dies_after = 1;
    listen();
    s_dies_after = 0;
    run(20);
    assert(s_st.listening && s_opens == 2 && shown() == 4);
    for (int i = 0; i < 4; i++) {
        assert(now_ticks() - heard(i)->last < 15 * DC_TICKS);
    }
    dc_air_listen(false);
    assert(!s_st.listening);
    s_refuse = OS_RF_E_BUSY;
    s_wifi = true;
    begin();
    s_refuse = OS_RF_E_BUSY;
    run(5);
    assert(!s_st.listening && s_st.err == DC_WIFI_ON);
    s_refuse = OS_RF_OK;
    s_wifi = false;
    begin();
    s_dies_after = 1;
    for (int i = 0; i < 20 && s_wanted; i++) {
        s_dies_after = -1; /* before any burst */
        s_taken = 0;
        listen();
    }
    assert(!s_st.listening && s_st.err == DC_RADIO_FAILED);
}

/* ---- the track and the notebook ---- */

static void test_track(void)
{
    static dc_track_t t;
    dc_track_init(&t);
    const int64_t at = 1000 * DC_TICKS;
    dc_msg_t id = {.kind = DC_MSG_IDENTITY, .rfpi = 0x0123401238ull};
    const dc_msg_t sys = {.kind = DC_MSG_SYSTEM, .carrier = 4, .slot = 7, .carriers = 0x3ff};
    dc_heard(&t, at, 4, -10, &sys); /* nobody's yet */
    dc_heard(&t, at + DC_FRAME, 4, -10, &id);
    const dc_base_t *b = dc_find(&t, id.rfpi);
    assert(b && !dc_shown(b) && !b->has_system);
    dc_heard(&t, at + 101 * DC_FRAME + 60, 4, -10, &sys);
    assert(dc_shown(b) && b->has_system && b->slot == 7);
    /* On another carrier, or elsewhere in the frame, it is somebody else's. */
    const uint32_t n = b->frames;
    dc_heard(&t, at + 102 * DC_FRAME, 5, -10, &sys);
    dc_heard(&t, at + 102 * DC_FRAME + 6667, 4, -10, &sys);
    assert(b->frames == n);
    /* The next frame, and the next that says something. */
    int c = 0;
    assert(dc_next(b, at + 105 * DC_FRAME, false, &c) == at + 105 * DC_FRAME + 60 && c == 4);
    dc_heard(&t, at + 107 * DC_FRAME + 60, 4, -10, &id);
    assert(dc_next(b, at + 108 * DC_FRAME, true, &c) == at + 117 * DC_FRAME + 60);
    assert(!dc_next(b, at + 1000 * DC_FRAME, false, &c));
    /* The system's part of another carrier is not believed. */
    const dc_msg_t wrong = {.kind = DC_MSG_SYSTEM, .carrier = 3, .slot = 1};
    dc_heard(&t, at + 109 * DC_FRAME + 60, 4, -10, &wrong);
    assert(b->slot == 7);
    /* Full of bases heard once, it keeps the ones confirmed. */
    for (uint64_t i = 0; i < 200; i++) {
        id.rfpi = 0x0555500000ull + i;
        dc_heard(&t, at + (int64_t)(300 + i) * DC_FRAME + 20000, 6, -20, &id);
    }
    assert(dc_find(&t, 0x0123401238ull) == b && dc_find(&t, id.rfpi));
    /* A minute's history, and nothing of the one before. */
    id.rfpi = 0x0123401238ull;
    for (int s = 0; s < 200; s++) {
        if (s % 2) {
            dc_heard(&t, at + (100 + s) * DC_TICKS, 4, (float)-s, &id);
        }
    }
    for (int back = 0; back < DC_HISTORY; back++) {
        const float v = dc_past(b, at + 299 * DC_TICKS, back);
        assert(back % 2 ? v <= DC_QUIET : fabsf(v + (float)(199 - back)) < .01f);
    }
    assert(dc_past(b, at + 400 * DC_TICKS, 5) <= DC_QUIET && dc_past(b, at + 299 * DC_TICKS, 60) <= DC_QUIET);
}

static uint8_t s_file[65536];
static int s_file_n = -1, s_writes;
int os_appdata_read(const char *name, void *out, size_t max)
{
    (void)name;
    if (s_file_n < 0) {
        return -1;
    }
    const size_t n = (size_t)s_file_n < max ? (size_t)s_file_n : max;
    memcpy(out, s_file, n);
    return (int)n;
}
bool os_appdata_write(const char *name, const void *data, size_t len)
{
    (void)name;
    assert(len <= sizeof s_file);
    memcpy(s_file, data, len);
    s_file_n = (int)len;
    s_writes++;
    return true;
}
static void test_book(void)
{
    dc_book_open();
    assert(!dc_book_find(5) && dc_book_meet(5, 1000) && !dc_book_find(5)->old);
    dc_book_name(5, "Casa");
    dc_book_save();
    dc_book_save();
    assert(s_writes == 1);
    dc_book_open();
    assert(dc_book_find(5)->old && dc_book_find(5)->first == 1000 && !strcmp(dc_book_find(5)->name, "Casa"));
    assert(dc_book_meet(5, 2000)->first == 1000);
    /* Full, the oldest without a name goes. */
    for (uint64_t i = 0; i < 2 * DC_KNOWN; i++) {
        assert(dc_book_meet(100 + i, 1));
    }
    assert(dc_book_find(5) && !dc_book_find(100) && dc_book_find(99 + 2 * DC_KNOWN));
    dc_book_save();
    /* A file cut short, or another's, is as none. */
    s_file_n -= 1;
    dc_book_open();
    assert(!dc_book_find(5));
}

int main(int argc, char **argv)
{
    static const struct {
        const char *name;
        void (*run)(void);
    } TEST[] = {{"frames", test_frames}, {"noise", test_noise}, {"messages", test_messages}, {"track", test_track},
        {"book", test_book}, {"search", test_search}, {"follow", test_follow}, {"closer", test_closer},
        {"session", test_session}};
    for (unsigned i = 0; i < sizeof TEST / sizeof TEST[0]; i++) {
        if (argc < 2 || !strcmp(argv[1], TEST[i].name)) {
            TEST[i].run();
            printf("dect %s: ok\n", TEST[i].name);
        }
    }
    return 0;
}
