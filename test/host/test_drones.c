/*
 * The Drone Detector's receiver against invented drones: frames written by a
 * transmitter of its own (drones_air.c), on their published calendar, sampled
 * by a fake co-processor on virtual time with the real one's limits. What it
 * must say is what the drones were told to send, never what the decoder said.
 */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "drones_air.h"

/* The receiver itself: the test calls the parts its task would. In the long
 * runs it looks only into the bursts that hold something of a frame; that the
 * others have none to find is test_noise's. */
#include "dr_rx.h"
static bool s_nothing;
static void find(const int16_t *iq, dr_found_t *f)
{
    if (s_nothing) {
        *f = (dr_found_t){0};
    } else {
        dr_find(iq, f);
    }
}
/* On its rounds of the band it finds the invented link in the bursts that hold
 * one; test_link has the real search. */
#include "dr_link.h"
static bool s_link;
static void find_link(const int16_t *iq, float quiet, dr_link_t *l)
{
    (void)iq;
    (void)quiet;
    *l = (dr_link_t){.likeness = s_link ? .9f : .3f, .level = s_link ? 60 : 4, .peak = s_link ? 80 : 5};
}
#define dr_link_find find_link
#define dr_find find
#include "dr_air.c"
#undef dr_find
#undef dr_link_find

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
/* 1.25 on a C5: the same air at 20 MS/s, of which a burst holds less. */
static double s_over = 1;
/* A signal drawn at 16 MS/s, as a C5 takes it: by its own spectrum, not by
 * the filter under test. */
static void faster(const float *f, float *out)
{
    enum { HALF = 40 };
    for (int i = 0; i < DR_BURST; i++) {
        const double at = i / 1.25;
        double re = 0;
        double im = 0;
        for (int k = (int)at - HALF; k <= (int)at + HALF; k++) {
            const double t = at - k;
            if (k >= 0 && k < DR_BURST && fabs(t) < HALF) {
                const double s = fabs(t) < 1e-9 ? 1 : sin(3.14159265358979 * t) / (3.14159265358979 * t);
                const double w = s * (.5 + .5 * cos(3.14159265358979 * t / HALF));
                re += w * f[2 * k];
                im += w * f[2 * k + 1];
            }
        }
        out[2 * i] = (float)re;
        out[2 * i + 1] = (float)im;
    }
}
static void to_samples(const float *f, double noise, int16_t *iq)
{
    static float fast[2 * DR_BURST];
    if (s_over > 1) {
        faster(f, fast);
        f = fast;
        noise *= sqrt(s_over); /* the same density over more band */
    }
    for (int i = 0; i < 2 * DR_BURST; i++) {
        const double v = f[i] + noise * normal() + (i & 1 ? -21 : 34); /* the converter's offset */
        iq[i] = (int16_t)(v > 511 ? 511 : v < -512 ? -512 : lrint(v));
    }
}

/* ---- the code and the waveform ---- */

static void test_code(void)
{
    /* The specification's worked example: its scrambled bits' SHA-256 is
     * 8a70e028f3fe6f2b..., and these are the same bits by a shorter hash. */
    uint8_t block[AIR_BLOCK];
    uint8_t bits[AIR_CODED];
    for (int i = 0; i < AIR_BLOCK; i++) {
        block[i] = (uint8_t)i;
    }
    air_code(block, bits);
    uint64_t h = 0xcbf29ce484222325ull;
    for (int i = 0; i < AIR_CODED; i += 8) {
        uint8_t b = 0;
        for (int k = 0; k < 8; k++) {
            b = (uint8_t)(b << 1 | bits[i + k]);
        }
        h = (h ^ b) * 0x100000001b3ull;
    }
    assert(h == 0x86bbdc116287e5edull);
    static float soft[DR_SOFT];
    uint8_t got[DR_BLOCK];
    for (int i = 0; i < DR_SOFT; i++) {
        soft[i] = bits[i] ? -2 : 2;
    }
    assert(dr_decode(soft, got) == DR_CODE_OK && !memcmp(got, block, DR_BLOCK));
    /* One bit in six wrong, as the weakest frames received have. */
    for (int i = 0; i < DR_SOFT; i++) {
        soft[i] = (float)((bits[i] ? -1 : 1) + normal());
    }
    assert(dr_decode(soft, got) == DR_CODE_OK && !memcmp(got, block, DR_BLOCK));
    memset(block, 0, sizeof block);
    air_code(block, bits);
    for (int i = 0; i < DR_SOFT; i++) {
        soft[i] = (float)((bits[i] ? -1 : 1) + normal());
    }
    assert(dr_decode(soft, got) == DR_CODE_ZEROS);
    for (int k = 0; k < 20; k++) {
        for (int i = 0; i < DR_SOFT; i++) {
            soft[i] = (float)normal();
        }
        assert(dr_decode(soft, got) == DR_CODE_BAD);
    }
}

static dr_code_t receive(const int16_t *iq, dr_found_t *f, float *snr, uint8_t *block)
{
    static float soft[DR_SOFT];
    static int16_t slow[2 * DR_BURST];
    if (s_over > 1) {
        assert(dr_from20(iq, DR_BURST, slow, DR_BURST) == 13107);
        iq = slow;
    }
    dr_find(iq, f);
    return dr_is_frame(f) && dr_demod(iq, f, soft, snr) ? dr_decode(soft, block) : DR_CODE_BAD;
}
static void test_frames(void)
{
    static float x[2 * DR_BURST];
    static int16_t iq[2 * DR_BURST];
    static air_frame_t f;
    uint8_t block[AIR_BLOCK];
    uint8_t got[DR_BLOCK];
    const uint8_t session[4] = {1, 2, 3, 4};
    /* Signal over noise in dB, frequency, place, older frame, echo */
    static const struct {
        double snr, hz, at;
        bool nine, echo;
    } CASE[] = {
        {30, 0, 3000, false, false},   {30, 5200, 3000.5, true, false}, {20, -7000, 7100.3, false, true},
        {10, 14000, 1300.7, true, true}, {3, -14000, 5000.2, false, false}, {1, 3000, 2000.9, true, false},
        {10, 29000, 4000.4, false, false}, {10, -31000, 4000.8, true, false}, {15, 1000, 12, false, false},  {15, 1000, 7200, true, false},
    };
    for (unsigned c = 0; c < sizeof CASE / sizeof CASE[0]; c++) {
        if (s_over > 1 && CASE[c].at + DR_FRAME > 13107) {
            continue; /* past the end of a C5's burst */
        }
        air_encrypted(c & 1, session, c + 9, block);
        air_frame(block, CASE[c].nine, &f);
        memset(x, 0, sizeof x);
        const double gain = 60;
        air_add(&f, x, DR_BURST, CASE[c].at, CASE[c].hz, gain, CASE[c].echo);
        /* A sample's noise power is spread over 16 MHz, the signal's over 9. */
        to_samples(x, gain * sqrt(16 / 9.0 / 2) * pow(10, -CASE[c].snr / 20), iq);
        dr_found_t at;
        float snr = 0;
        const dr_code_t r = receive(iq, &at, &snr, got);
        printf("  frame %u: refs %.3f %.3f at %+.1f, snr %.1f, code %d\n", c, (double)at.first,
            (double)at.second, at.at - DR_REF_AT - CASE[c].at, (double)snr, r);
        assert(r == DR_CODE_OK && !memcmp(got, block, DR_BLOCK));
        /* In the older frames the first of the eight has a prefix 8 shorter. */
        const double start = CASE[c].at - (CASE[c].nine ? 8 / .96 : 0);
        assert(fabs(at.at - DR_REF_AT - start) < 4);
        assert(CASE[c].echo || fabs(snr - CASE[c].snr) < 4);
    }
}
static void test_noise(void)
{
    static float x[2 * DR_BURST];
    static int16_t iq[2 * DR_BURST];
    static air_frame_t f;
    uint8_t block[AIR_BLOCK];
    float top1 = 0;
    float top2 = 0;
    for (int k = 0; k < 400; k++) {
        memset(x, 0, sizeof x);
        if (k % 2) {
            /* Somebody else's OFDM: a frame whose references were scrambled. */
            for (int i = 0; i < AIR_BLOCK; i++) {
                block[i] = (uint8_t)(uniform() * 256);
            }
            if (k % 40 == 1) {
                air_frame(block, true, &f);
                for (int i = 0; i < 5400; i++) {
                    f.cr[i] = uniform() < .5 ? -.7 : .7;
                    f.ci[i] = uniform() < .5 ? -.7 : .7;
                }
            }
            air_add(&f, x, DR_BURST, uniform() * 9000, 4000, 80, false);
        }
        to_samples(x, 12, iq);
        dr_found_t at;
        dr_find(iq, &at);
        top1 = at.first > top1 ? at.first : top1;
        top2 = at.second > top2 ? at.second : top2;
        assert(!dr_is_frame(&at));
    }
    printf("  noise: refs up to %.3f %.3f\n", (double)top1, (double)top2);
    memset(iq, 0, sizeof iq);
    dr_found_t at;
    dr_find(iq, &at);
    assert(!dr_is_frame(&at));
}

/* ---- the messages ---- */

static const air_open_t OLD = {.serial = "1SAMPLE0000001", .product = 63, .state = 0x1372,
    .lat = 0.0012, .lon = -0.0034, .pilot_lat = 0.0001, .pilot_lon = -0.0020,
    .altitude_m = 129, .height_dm = 625, .north = -300, .east = 400};

#define STEP 3e-6 /* degrees: half the unit positions are sent in */
static void test_messages(void)
{
    uint8_t b[AIR_BLOCK];
    dr_msg_t m;
    air_open(&OLD, b);
    dr_parse(DR_CODE_OK, b, &m);
    assert(m.kind == DR_MSG_OPEN && !strcmp(m.serial, OLD.serial) && m.product == 63);
    assert(m.in_air && m.motors && m.has_height && fabsf(m.height_m - 62.5f) < .01f);
    assert(m.has_speed && fabsf(m.speed_ms - 5) < .01f);
    assert(m.has_position && fabs(m.lat - OLD.lat) < STEP && fabs(m.lon - OLD.lon) < STEP);
    assert(m.has_pilot && fabs(m.pilot_lat - OLD.pilot_lat) < STEP &&
           fabs(m.pilot_lon - OLD.pilot_lon) < STEP);
    assert(!strcmp(dr_model(m.product), "Mini 2") && dr_generation(m.product) == 2);
    assert(dr_generation(66) == 3 && !dr_model(112) && !dr_generation(112));
    /* A degree of latitude and one of longitude at 60 north */
    assert(fabsf(dr_distance_m(10, 20, 11, 20) - 111195) < 20);
    assert(fabsf(dr_distance_m(60, 179.5, 60, -179.5) - 55597) < 60);
    /* No fix: zeros, and the state says so. */
    air_open_t o = OLD;
    o.state = 0x12;
    o.lat = o.lon = o.pilot_lat = o.pilot_lon = 0;
    air_open(&o, b);
    dr_parse(DR_CODE_OK, b, &m);
    assert(m.kind == DR_MSG_OPEN && !m.in_air && !m.has_position && !m.has_pilot && !m.has_height);
    /* Spaces in a serial number, as a Mini 2 pads its own */
    o.serial = "1SAMPLE 00001 ";
    air_open(&o, b);
    dr_parse(DR_CODE_OK, b, &m);
    assert(!strcmp(m.serial, "1SAMPLE 00001"));
    /* What the state calls valid and cannot be */
    o = OLD;
    o.lat = 91;
    air_open(&o, b);
    dr_parse(DR_CODE_OK, b, &m);
    assert(!m.has_position);
    b[20] ^= 1;
    dr_parse(DR_CODE_OK, b, &m);
    assert(m.kind == DR_MSG_OTHER);
    const uint8_t session[4] = {0xde, 0xad, 0xbe, 0xef};
    for (int key = 0; key < 2; key++) {
        air_encrypted(key, session, 5, b);
        dr_parse(DR_CODE_OK, b, &m);
        assert(m.kind == DR_MSG_ENCRYPTED && !memcmp(m.session, session, 4));
    }
    memset(b, 0, sizeof b);
    dr_parse(DR_CODE_ZEROS, b, &m);
    assert(m.kind == DR_MSG_EMPTY);
    b[172] = 7;
    dr_parse(DR_CODE_OK, b, &m);
    assert(m.kind == DR_MSG_EMPTY);
    dr_parse(DR_CODE_BAD, b, &m);
    assert(m.kind == DR_MSG_NONE);
    /* Anything at all, with a length and a CRC that agree or not */
    for (int k = 0; k < 20000; k++) {
        for (int i = 0; i < AIR_BLOCK; i++) {
            b[i] = (uint8_t)(uniform() * 256);
        }
        if (k % 2 && b[0] + 3 <= AIR_BLOCK) {
            const uint16_t c = dr_crc16(b, b[0] + 1);
            b[b[0] + 1] = (uint8_t)c;
            b[b[0] + 2] = (uint8_t)(c >> 8);
        }
        dr_parse(DR_CODE_OK, b, &m);
    }
}

/* ---- a sky of drones, and the fake co-processor ---- */

typedef struct {
    bool old;
    double phase; /* when its frame 0 goes out, seconds */
    double fast;  /* its clock's error */
    int count;    /* where its calendar starts */
    double on, off, takeoff;
    uint8_t session[4];
    double gain;
} sky_t;
static sky_t s_sky[4];
static int s_drones;

static int64_t s_now = 5000000; /* us, the P4's */
static double s_task;           /* us, when the radio task is next free */
static bool s_timed;
static uint32_t s_due;
/* The bursts taken and not yet read: with every slot full the radio waits. */
static struct {
    double tick, start, ready;
    uint32_t hz;
} s_slot[SLOTS];
static int s_held;
static double s_zero;   /* us, when the co-processor's clock read 0 */
static int s_opens, s_dies_after, s_taken;
static os_rf_err_t s_refuse;
static double s_load = 1;
static uint32_t s_tuned, s_tunings;
static double s_link_on, s_link_off; /* seconds; the link is around 2456 MHz */
static const dr_cfg_t PLAIN = {.khz = DR_CHANNEL_KHZ};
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
    f->iq_samples_max = DR_BURST;
    f->iq_rate_count = 2;
    f->iq_rate_hz[0] = 40000000;
    f->iq_rate_hz[1] = s_over > 1 ? 20000000 : 16000000;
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
    assert(c->mode == OS_RF_IQ && c->iq_rate_hz == (s_over > 1 ? 20000000 : 16000000) && !c->iq_period_ticks);
    if (s_refuse != OS_RF_OK) {
        return s_refuse;
    }
    s_opens++;
    s_tuned = c->freq_hz;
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
    s_tunings++;
    return OS_RF_OK;
}
/* Whether a drone's frame n goes out on the channel listened to. */
static bool on_channel(const sky_t *d, int n)
{
    if (d->old) { /* 13 on each of eight channels, by the order seen on one model */
        static const char ORDER[] = "22217401246253447463035102657265";
        return ORDER[(n + d->count) / 13 % 32] == '2';
    }
    const int r = ((n + d->count) % 256 + 255) % 256;
    return (r + 6) % 7 == 0;
}
static void sample(double from_us, uint32_t hz, int16_t *iq)
{
    static float x[2 * DR_BURST];
    static air_frame_t f;
    s_nothing = true;
    memset(x, 0, sizeof x);
    const double from = from_us * 1e-6;
    /* A third of its bursts tell it, on three of the centres. */
    s_link = from > s_link_on && from < s_link_off && hz >= 2448000000u && hz <= 2464000000u && uniform() < .33;
    for (int i = 0; i < s_drones && hz == DR_CHANNEL_KHZ * 1000u; i++) {
        const sky_t *d = &s_sky[i];
        const double grid = .64 * (1 + d->fast);
        const int n = (int)ceil((from - .0007 - d->phase) / grid);
        const double t = d->phase + n * grid;
        if (n < 0 || t > from + .00103 || t < d->on || t > d->off || !on_channel(d, n)) {
            continue;
        }
        s_nothing = false;
        uint8_t block[AIR_BLOCK] = {0};
        if (d->old) {
            air_open(&OLD, block);
        } else if (t > d->takeoff) {
            air_encrypted(n % 8 == 0, d->session, (uint32_t)n, block);
        } else if (n % 4) {
            memcpy(block + 169, "\xac\x18\xbb\xd3", 4);
        }
        air_frame(block, d->old, &f);
        air_add(&f, x, DR_BURST, (t - from) * 16e6 * (1 + COPROC_FAST), -4000, d->gain, false);
    }
    if (!s_nothing) {
        to_samples(x, 12, iq);
    }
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
    assert(cap == DR_BURST * 4);
    sample(s_slot[0].start, s_slot[0].hz, buf);
    r->freq_hz = s_slot[0].hz;
    s_taken++;
    s_now = s_slot[0].ready > (double)s_now ? (int64_t)s_slot[0].ready : s_now;
    r->type = OS_RF_REC_IQ;
    r->bytes = DR_BURST * 4;
    r->iq_t = (uint32_t)(int64_t)s_slot[0].tick;
    r->t_us = (int64_t)s_slot[0].ready;
    if (s_held-- == SLOTS && s_task < (double)s_now) {
        s_task = (double)s_now;
    }
    memmove(s_slot, s_slot + 1, sizeof s_slot - sizeof s_slot[0]);
    return true;
}

static void begin_with(dr_cfg_t cfg)
{
    memset(&s_st, 0, sizeof s_st);
    s_st.cfg = cfg;
    s_tunings = 0;
    memset(&s_air, 0, sizeof s_air);
    s_lock = (SemaphoreHandle_t)1;
    s_running = true;
    s_opens = s_dies_after = 0;
    s_refuse = OS_RF_OK;
    dr_air_listen(true);
}
static void begin(void)
{
    begin_with(PLAIN);
}
static void run(double seconds)
{
    const int64_t end = s_now + (int64_t)(seconds * 1e6);
    while (s_now < end && s_wanted) {
        const uint32_t before = s_st.bursts;
        listen();
        if (s_st.bursts != before) {
            s_now += (int64_t)(16000 * s_load * (1 + .2 * uniform())); /* looking into it */
        }
    }
}
static int shown(void)
{
    int n = 0;
    for (int i = 0; i < DR_DRONES; i++) {
        n += s_st.track.drone[i].shown;
    }
    return n;
}
static int sent(const sky_t *d, double from, double to)
{
    int n = 0;
    const double grid = .64 * (1 + d->fast);
    for (int k = 0; d->phase + k * grid < to; k++) {
        const double t = d->phase + k * grid;
        n += t >= from && t >= d->on && t <= d->off && on_channel(d, k);
    }
    return n;
}
static dr_drone_t *found(int radio)
{
    for (int i = 0; i < DR_DRONES; i++) {
        dr_drone_t *d = &s_st.track.drone[i];
        if (d->shown && (int)d->radio == radio) {
            return d;
        }
    }
    return NULL;
}
static double seconds(void)
{
    return (double)s_now / 1e6;
}
/* Runs until a drone of that radio shows, up to a limit. */
static dr_drone_t *until(int radio, double limit)
{
    const double from = seconds();
    while (!found(radio) && seconds() - from < limit) {
        run(1);
    }
    printf("  first frame after %.0f s\n", seconds() - from);
    return found(radio);
}
static void followed(const dr_drone_t *d, const sky_t *k, double for_s, double at_least)
{
    const double from = seconds();
    const uint32_t before = d->frames;
    run(for_s);
    const int all = sent(k, from, seconds());
    printf("  heard %u of %d frames in %.0f s\n", (unsigned)(d->frames - before), all, for_s);
    assert(d->frames - before >= all * at_least);
}

static void test_new(void)
{
    s_drones = 1;
    s_sky[0] = (sky_t){.phase = .31, .fast = 9e-6, .count = 100, .off = 1e9, .session = {9, 8, 7, 6}, .gain = 40};
    begin();
    dr_drone_t *d = until(DR_RADIO_ENCRYPTED, 3000);
    assert(d && shown() == 1);
    /* Eleven minutes: the calendar's count wraps four times on the way. */
    followed(d, &s_sky[0], 660, .93);
    assert(shown() == 1 && d->msg.kind == DR_MSG_ENCRYPTED && !memcmp(d->msg.session, s_sky[0].session, 4));
    assert(!d->empty && d->measured && fabs(d->grid / DR_GRID - 1 - 9e-6 - COPROC_FAST) < 5e-7);
    assert(dr_signal(d, s_air.ticks, 0) > 0 || dr_signal(d, s_air.ticks, 1) > 0);
}
static void test_old(void)
{
    s_drones = 1;
    s_sky[0] = (sky_t){.old = true, .phase = .5, .fast = -12e-6, .count = 40, .off = 1e9, .gain = 40};
    begin();
    dr_drone_t *d = until(DR_RADIO_OPEN, 3000);
    assert(d && dr_drone_generation(d) == 2);
    /* Its channel comes back after up to 96 s: the grid must still hold. */
    followed(d, &s_sky[0], 600, .8);
    assert(shown() == 1 && !strcmp(d->msg.serial, OLD.serial));
}
/* On the ground its frames say nothing; it takes off, and it is the same. */
static void test_takeoff(void)
{
    s_drones = 1;
    s_sky[0] = (sky_t){.phase = .1, .fast = 3e-6, .count = 5, .off = 1e9, .takeoff = 1e9, .session = {1, 1, 2, 3}, .gain = 40};
    begin();
    dr_drone_t *d = until(DR_RADIO_ENCRYPTED, 3000);
    assert(d && d->empty && d->msg.kind == DR_MSG_NONE && shown() == 1);
    const uint32_t id = d->id;
    s_sky[0].takeoff = seconds() + 30;
    run(60);
    assert(shown() == 1 && d->id == id && !d->empty && d->msg.session[3] == 3);
    /* Gone: kept half an hour, then not. */
    s_sky[0].off = seconds();
    run(600);
    assert(shown() == 1);
    s_st.track.drone[d - s_st.track.drone].last -= 1500 * DR_TICKS;
    run(5);
    assert(shown() == 0);
}
static void test_several(void)
{
    s_drones = 3;
    s_sky[0] = (sky_t){.phase = .1, .fast = 3e-6, .count = 5, .off = 1e9, .session = {1, 1, 1, 1}, .gain = 40};
    s_sky[1] = (sky_t){.phase = .4, .fast = -8e-6, .count = 77, .off = 1e9, .session = {2, 2, 2, 2}, .gain = 30};
    s_sky[2] = (sky_t){.old = true, .phase = .11, .fast = 5e-6, .count = 200, .off = 1e9, .gain = 50};
    begin();
    const double from = seconds();
    /* Following one must not stop it from finding the next. */
    while (shown() < 3 && seconds() - from < 4000) {
        run(1);
    }
    printf("  all three after %.0f s\n", seconds() - from);
    assert(shown() == 3);
    run(400);
    assert(shown() == 3);
    for (int i = 0; i < DR_DRONES; i++) {
        const dr_drone_t *d = &s_st.track.drone[i];
        if (d->shown) {
            printf("  %s: %u frames\n", d->radio == DR_RADIO_OPEN ? "old" : "new", (unsigned)d->frames);
            assert(s_air.ticks - d->last < 150 * DR_TICKS && d->frames > 30);
        }
    }
}
static void test_session(void)
{
    s_drones = 1;
    s_sky[0] = (sky_t){.phase = .31, .count = 100, .off = 1e9, .session = {9, 8, 7, 6}, .gain = 40};
    /* Something else holds the radio; and then the Wi-Fi station does. */
    begin();
    s_refuse = OS_RF_E_BUSY;
    run(1);
    assert(s_st.err == DR_RADIO_FAILED && !s_st.listening);
    s_wifi = true;
    begin();
    s_refuse = OS_RF_E_BUSY;
    run(1);
    assert(s_st.err == DR_WIFI_ON && !s_st.listening);
    s_wifi = false;
    /* A session that ends goes on in another, whose clock starts over. */
    begin();
    dr_drone_t *d = until(DR_RADIO_ENCRYPTED, 3000);
    assert(d);
    const uint32_t id = d->id;
    s_dies_after = s_taken + 1;
    const int opens = s_opens;
    run(.2);
    s_dies_after = 0;
    s_drones = 0;
    run(20);
    assert(s_opens > opens && s_st.err == DR_OK && d->id == id && !d->timed);
    s_drones = 1;
    const uint32_t before = d->frames;
    const double from = seconds();
    while (d->frames == before && seconds() - from < 3000) {
        run(1);
    }
    assert(shown() == 1 && d->id == id && d->timed);
    /* And one that never gives a burst, in the end, is said. */
    begin();
    s_dies_after = 0;
    s_refuse = OS_RF_OK;
    for (int i = 0; i < 20 && s_wanted; i++) {
        s_dies_after = -1;
        listen();
        if (s_air.s) {
            again(OS_RF_E_FAILED);
        }
    }
    assert(s_st.err == DR_RADIO_FAILED && !s_st.listening);
}
/* The board at its slowest: 100 ms to look into each burst. */
static void test_slow(void)
{
    s_load = 7;
    s_drones = 1;
    s_sky[0] = (sky_t){.phase = .31, .fast = 9e-6, .count = 30, .off = 1e9, .session = {9, 8, 7, 6}, .gain = 40};
    begin();
    dr_drone_t *d = until(DR_RADIO_ENCRYPTED, 6000);
    assert(d);
    followed(d, &s_sky[0], 300, .6);
}

/* The link by its shape, whatever its root and wherever its middle is, and
 * nothing else that may be on the air. */
static void test_link(void)
{
    static float x[2 * DR_BURST];
    static int16_t iq[2 * DR_BURST];
    dr_link_t l;
    for (int k = 0; k < 48; k++) {
        const bool wide = k % 2;
        const int carriers = wide ? 601 : 1201;
        const int root = 40 + (int)(uniform() * (carriers - 80));
        const double snr = k < 24 ? 4 : 20;
        memset(x, 0, sizeof x);
        /* The filter keeps a quarter of the noise and of a link all of the band wide, all */
        air_link(x, DR_BURST, 300 * uniform() - 100, 8e6 * uniform() - 4e6, 14 * pow(10, snr / 20), carriers,
            wide ? 30e3 : 15e3, root);
        to_samples(x, 10, iq);
        dr_link_find(iq, 0, &l);
        const double off = fabs(l.root - (1 - (double)root / carriers));
        assert(dr_is_link(&l) && l.carriers_khz == (wide ? 30 : 15) && off < .01);
    }
    float most = 0;
    for (int k = 0; k < 60; k++) {
        memset(x, 0, sizeof x);
        for (int i = 0; i < DR_BURST; i++) {
            const double t = i / 16e6;
            const double chirp = 3.14159265 * 2e9 * (k % 7) * t * t;
            x[2 * i] = k % 5 == 1 ? (float)(200 * cos(6.2831853 * 3e5 * k * t)) : 0;
            x[2 * i] += k % 5 == 2 && i % 5000 < 3 ? 500 : 0;
            x[2 * i] += k % 5 == 3 ? (float)(150 * cos(chirp)) : 0;
            x[2 * i + 1] += k % 5 == 3 ? (float)(150 * sin(chirp)) : 0;
        }
        if (k % 5 == 4) { /* the same symbols without the telling ones, and Wi-Fi's */
            const double apart[3] = {15e3, 30e3, 312.5e3};
            air_link(x, DR_BURST, 100 * uniform(), 2e6 * uniform(), 150, k % 3 == 2 ? 53 : 601, apart[k % 3], 0);
        }
        to_samples(x, 10, iq);
        dr_link_find(iq, 0, &l);
        most = l.likeness > most ? l.likeness : most;
        assert(!dr_is_link(&l));
    }
    printf("  the likest that is none: %.2f\n", (double)most);
    /* Noise alone is not even looked into once its level is known. */
    memset(x, 0, sizeof x);
    to_samples(x, 10, iq);
    dr_link_find(iq, 0, &l);
    dr_link_find(iq, l.level, &l);
    assert(l.likeness == 0 && l.level > 0);
}

/* How the radio's time is shared out. */
static void test_rounds(void)
{
    dr_cfg_t cfg = {.links = true, .first_s = 20, .again_s = 60, .khz = DR_CHANNEL_KHZ};
    s_drones = 0;
    s_link_on = s_link_off = 0;
    begin_with(cfg);
    run(15);
    assert(s_st.first && s_st.round && !s_st.link.id && s_st.until_us);
    run(10);
    assert(!s_st.first && !s_st.round && s_tuned == cfg.khz * 1000);
    double away = 0;
    for (int i = 0; i < 6000; i++) {
        run(.1);
        away += s_st.round;
    }
    printf("  away from DroneID %.1f %% of the time\n", away / 60);
    assert(away / 6000 > .02 && away / 6000 < .15);

    /* A link: soon told, kept while it lasts, gone soon after. */
    s_link_on = seconds() + 5;
    s_link_off = s_link_on + 300;
    const double from = s_link_on;
    while (!s_st.link.id && seconds() < from + 200) {
        run(.1);
    }
    printf("  a link told after %.0f s\n", seconds() - from);
    assert(s_st.link.id == DR_LINK_ID && s_st.link.khz >= 2448000 && s_st.link.khz <= 2464000 && seconds() - from < 75);
    away = 0;
    int n = 0;
    while (seconds() < s_link_off - 1) {
        run(.1);
        assert(s_st.link.id);
        away += s_st.round;
        n++;
    }
    printf("  with it, away %.1f %%\n", 100 * away / n);
    assert(away / n < .1 && s_st.link.snr_db > 15 && dr_signal(&s_st.link, s_air.ticks, 2) != DR_NO_SIGNAL);
    run(45);
    assert(!s_st.link.id);

    /* The drone it is of is identified: that says all, and it is followed. */
    s_link_on = seconds();
    s_link_off = 1e9;
    s_drones = 1;
    s_sky[0] = (sky_t){.phase = .31, .fast = 9e-6, .count = 100, .off = 1e9, .session = {9, 8, 7, 6}, .gain = 40};
    begin_with(cfg);
    run(20);
    assert(s_st.link.id && !s_st.first);
    dr_drone_t *d = until(DR_RADIO_ENCRYPTED, 4000);
    assert(d && !s_st.link.id);
    s_tunings = 0;
    followed(d, &s_sky[0], 300, .93);
    assert(!s_st.link.id && !s_tunings);

    /* As it is set: never again, not at all, another channel. */
    s_drones = 0;
    s_link_on = s_link_off = 0;
    cfg.again_s = 0;
    begin_with(cfg);
    run(25);
    s_tunings = 0;
    run(600);
    assert(!s_tunings && !s_st.round);
    cfg.links = false;
    cfg.khz = 2414500;
    dr_air_set(&cfg);
    run(5);
    assert(s_tuned == 2414500000u && s_tunings == 1);
    begin_with(cfg);
    s_link_off = 1e9;
    run(100);
    assert(!s_tunings && !s_st.link.id && !s_st.first && s_tuned == 2414500000u);
}

/* V2 and the AIR: a drone of each kind on a C5. */
static void test_c5(void)
{
    s_over = 1.25;
    test_frames();
    test_new();
    test_old();
    test_several();
    s_over = 1;
}

int main(int argc, char **argv)
{
    static const struct {
        const char *name;
        void (*run)(void);
    } TEST[] = {{"code", test_code}, {"frames", test_frames}, {"noise", test_noise}, {"messages", test_messages},
        {"new", test_new}, {"old", test_old}, {"takeoff", test_takeoff}, {"several", test_several},
        {"session", test_session}, {"slow", test_slow}, {"link", test_link},
        {"rounds", test_rounds}, {"c5", test_c5}};
    for (unsigned i = 0; i < sizeof TEST / sizeof TEST[0]; i++) {
        if (argc < 2 || !strcmp(argv[1], TEST[i].name)) {
            TEST[i].run();
            printf("drones %s: ok\n", TEST[i].name);
        }
    }
    return 0;
}
