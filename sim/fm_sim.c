/*
 * The simulator's stand-in for the LR2021 as an I/Q receiver (board_iq.h):
 * made-up bands at the rate the chip hands them over, so what listens to them
 * is the firmware's and the apps' own. FM broadcast (fm_air.h), and 2G beacons
 * at 900 MHz (gsm_air.h), and NB-IoT cells at 800 MHz (nb_air.h).
 *
 * With AETHER_SIM_LORA=lr2021 on V1, or as V2 and the AIR. A clear one, one
 * whose name turns, a noisy one, one without RDS and one whose clock is off;
 * AETHER_SIM_FM=empty leaves nothing on the air, =fail makes the radio refuse.
 *
 * The 2G cells are three operators', with made-up areas and numbers: one is
 * weak, one can be heard but not read, one bars calls, and one uses a list of
 * channels on both sides of number 0.
 */
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "board.h"
#include "board_iq.h"
#include "fm_air.h"
#include "gsm_air.h"
#include "nb_air.h"

#define PAIRS 1000 /* 4 ms */

static const fm_air_station_t BAND[] = {
    {.hz = 89300000,
        .amplitude = 50,
        .tone_hz = 330,
        .pi = 0xE101,
        .pty = 1,
        .names = {"NOTICIAS"},
        .text = "Las noticias de las ocho"},
    {.hz = 92400000, .amplitude = 55, .tone_hz = 220, .pi = 0xE102, .pty = 14, .names = {"CLASICA "}},
    {.hz = 95100000, .amplitude = 5, .tone_hz = 262, .pi = 0xE103, .pty = 10, .names = {"ONDA SUR"}},
    {.hz = 97700000,
        .amplitude = 60,
        .tone_hz = 440,
        .pi = 0xE104,
        .pty = 10,
        .names = {"RADIO 97"},
        .text = "Ana Torres - Caminos del norte"},
    {.hz = 99500000, .amplitude = 40, .tone_hz = 294},
    {.hz = 102100000,
        .amplitude = 45,
        .tone_hz = 349,
        .pi = 0xE105,
        .pty = 15,
        .names = {" NOCHE  ", " CLARA  ", "DEL MAR "}},
    {.hz = 105800000,
        .amplitude = 38,
        .tone_hz = 392,
        .pi = 0xE106,
        .pty = 20,
        .names = {"VERBENA "},
        .ppm = -60},
};

typedef struct {
    int channel, bsic, mnc, lac, ci;
    float amplitude, dbm, echo;
    int own[5];  /* its channels, the beacon's first */
    int near[8]; /* and its neighbours' */
    bool barred;
} tower_t;
static const tower_t TOWERS[] = {
    {107, 43, 1, 1000, 10234, 60, -62, 0, {98, 107, 113}, {100, 101, 104, 109, 118, 121}, false},
    {100, 40, 1, 1000, 10235, 60, -71, 0.5f, {95, 100}, {98, 104, 107, 109, 121}, false},
    {121, 12, 1, 1000, 10311, 40, -83, 0, {121}, {100, 107}, true},
    {984, 25, 3, 3000, 2001, 60, -66, 0.4f, {984, 990, 996, 1002}, {978, 981, 987, 1000, 1010, 0, 3}, false},
    {987, 31, 3, 3000, 2004, 45, -79, 0, {987, 1011}, {984, 1000}, false},
    {45, 24, 7, 7000, 132, 60, -68, 0, {45, 51, 57}, {1, 2, 48, 70, 71, 72}, false},
    {72, 61, 7, 7000, 140, 50, -77, 0.6f, {60, 72}, {45, 48}, false},
    {48, 7, 7, 7000, 151, 16, -96, 0, {48}, {45, 72}, false}, /* under the noise */
};
#define TOWERS_N (int)(sizeof TOWERS / sizeof TOWERS[0])
static gsm_air_cell_t s_cells[TOWERS_N];

static int count(const int *n, int max)
{
    int k = 0;
    while (k < max && n[k]) {
        k++;
    }
    return k;
}
static void list(uint8_t *out, const int *n, int max)
{
    int k = count(n, max);
    if (n[0] > 124) { /* its channels go through 0, which ends the shorter ones */
        while (k < max && (n[k] || (k + 1 < max && n[k + 1]))) {
            k++;
        }
        gsm_air_variable(out, n, k);
    } else {
        gsm_air_bitmap(out, n, k);
    }
}
static void build_towers(void)
{
    for (int i = 0; i < TOWERS_N; i++) {
        const tower_t *t = &TOWERS[i];
        gsm_air_cell_t *c = &s_cells[i];
        uint8_t l[16];
        *c = (gsm_air_cell_t){.khz = (uint32_t)(935000 + 200 * (t->channel > 124 ? t->channel - 1024 : t->channel)),
            .bsic = t->bsic,
            .amplitude = t->amplitude,
            .dbm = t->dbm,
            .echo = t->echo,
            .ahead = 0.00061 * i,
            .fn = 123456 + 7001 * i,
            .ppm = 0.2f};
        list(l, t->own, 5);
        gsm_air_si1(c->si[0], l);
        list(l, t->near, 8);
        gsm_air_si2(c->si[1], l);
        gsm_air_si3(c->si[2], 214, t->mnc, t->lac, t->ci, t->barred);
        gsm_air_si4(c->si[3], 214, t->mnc, t->lac);
        memcpy(c->si[4], c->si[1], 23);
        memcpy(c->si[5], c->si[1], 23);
        memcpy(c->si[6], c->si[2], 23);
        memcpy(c->si[7], c->si[3], 23);
    }
}

/* NB-IoT: one operator beside its 4G carrier with a second cell under the
 * first, one with a channel of its own that another carrier announces, and one
 * that bars. */
typedef struct {
    uint32_t khz;
    int raster, place, pci, ports, mnc, tac;
    uint32_t cell;
    float amplitude, dbm;
    bool barred, more; /* more: it announces another carrier */
} thing_t;
static const thing_t THINGS[] = {
    {796100, 7500, 2, 61, 2, 1, 1000, 100 << 8 | 41, 60, -68, false, false},
    {796100, 7500, 2, 184, 2, 1, 1000, 102 << 8 | 42, 24, -76, false, false},
    {801000, 0, 3, 302, 1, 7, 7000, 731 << 8 | 41, 50, -74, false, false},
    {812400, 2500, 2, 303, 2, 7, 7000, 731 << 8 | 42, 45, -79, false, true},
    {816300, -7500, 2, 77, 2, 3, 3000, 415 << 8 | 43, 40, -83, true, false},
};
#define THINGS_N (int)(sizeof THINGS / sizeof THINGS[0])
static nb_air_cell_t s_things[THINGS_N];
static void build_things(void)
{
    /* Their second and third messages, as srsRAN's encoder packs invented ones:
     * answered at 837 MHz with three levels of coverage; at 801 MHz, more. */
    static const char SI[] = "004269ab165960447d41fa1025232a225ab33466331af125420158dfa0205844449f8317a2120e050140107884ad";
    static const char NEXT[] = "000c0260c352cf1884d0";
    for (int i = 0; i < THINGS_N; i++) {
        const thing_t *t = &THINGS[i];
        nb_air_cell_t *c = &s_things[i];
        *c = (nb_air_cell_t){.khz = t->khz,
            .raster = t->raster,
            .place = t->place,
            .pci = t->pci,
            .ports = t->ports,
            .amplitude = t->amplitude,
            .dbm = t->dbm,
            .ahead = 0.00231 * i,
            .frame = 700 * i + 5,
            .ppm = 0.2f,
            .sib1 = 6};
        nb_air_sib1(c, 214, t->mnc, t->tac, t->cell, t->barred, t->more ? 2 : 1, 1);
        nb_air_hex(&c->si[0].m, 440, SI);
        nb_air_hex(&c->si[1].m, 120, NEXT);
    }
}

static pthread_t s_thread;
static bool s_joinable;
static atomic_bool s_run;
static atomic_uint s_want;
static _Atomic(board_iq_state_t) s_state;
static _Atomic(float) s_dbm;
static board_iq_sink s_sink;
static void *s_ctx;

static bool is(const char *what)
{
    const char *v = getenv("AETHER_SIM_FM");
    return v && !strcmp(v, what);
}

static void *air(void *arg)
{
    (void)arg;
    struct timespec wait = {0, 60 * 1000000};
    nanosleep(&wait, NULL);
    if (is("fail")) {
        atomic_store(&s_state, BOARD_IQ_FAILED);
        return NULL;
    }
    fm_air_t a = {
        .stations = BAND, .n = is("empty") ? 0 : (int)(sizeof BAND / sizeof BAND[0]), .noise = 3, .seed = 9};
    int8_t iq[2 * PAIRS];
    uint32_t hz = 0;
    uint32_t seed = 5;
    static int64_t at_pair; /* the stations go on while nobody listens */
    build_towers();
    build_things();
    struct timespec due;
    clock_gettime(CLOCK_MONOTONIC, &due);
    while (atomic_load(&s_run)) {
        const uint32_t want = atomic_load(&s_want);
        const bool first = want != hz;
        if (first) {
            hz = want;
            fm_air_tune(&a, hz);
            atomic_store(&s_dbm, hz < 900000000 ? nb_air_dbm(s_things, a.n ? THINGS_N : 0, hz / 1000, -108)
                                                : gsm_air_dbm(s_cells, a.n ? TOWERS_N : 0, hz / 1000, -106));
            atomic_store(&s_state, BOARD_IQ_RUNNING);
        }
        if (hz >= 700000000 && hz < 900000000) {
            memset(iq, 0, sizeof iq);
            nb_air_read(s_things, a.n ? THINGS_N : 0, hz / 1000, at_pair, 7, &seed, iq, PAIRS);
        } else if (hz < 900000000) {
            fm_air_read(&a, iq, PAIRS);
        } else {
            gsm_air_read(s_cells, a.n ? TOWERS_N : 0, hz / 1000, at_pair, 12, &seed, iq, PAIRS);
        }
        at_pair += PAIRS;
        for (size_t at = 0; at < sizeof iq; at += 1000) {
            s_sink(iq + at, 1000, hz, first && !at, s_ctx);
        }
        due.tv_nsec += 4000000;
        if (due.tv_nsec >= 1000000000) {
            due.tv_nsec -= 1000000000;
            due.tv_sec++;
        }
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        const long ahead = (due.tv_sec - now.tv_sec) * 1000000000L + (due.tv_nsec - now.tv_nsec);
        if (ahead > 0) {
            nanosleep(&(struct timespec){0, ahead}, NULL);
        } else {
            due = now; /* a slow machine: late, not in a burst */
        }
    }
    return NULL;
}

bool board_iq_available(void)
{
    return board_lora_spectrum_available();
}
bool board_fm_available(void)
{
    return board_lora_spectrum_available();
}

bool board_iq_start(uint32_t hz, uint8_t gain, board_iq_sink sink, void *ctx)
{
    (void)gain; /* the made-up bands are at the level it should give */
    board_iq_stop();
    s_sink = sink;
    s_ctx = ctx;
    atomic_store(&s_want, hz);
    atomic_store(&s_run, true);
    atomic_store(&s_state, BOARD_IQ_STARTING);
    s_joinable = pthread_create(&s_thread, NULL, air, NULL) == 0;
    return s_joinable;
}

void board_iq_tune(uint32_t hz)
{
    atomic_store(&s_want, hz);
}

void board_iq_stop(void)
{
    atomic_store(&s_run, false);
    if (s_joinable) {
        pthread_join(s_thread, NULL);
        s_joinable = false;
    }
    atomic_store(&s_state, BOARD_IQ_OFF);
}

board_iq_state_t board_iq_state(void)
{
    return atomic_load(&s_state);
}

float board_iq_rssi(void)
{
    return atomic_load(&s_state) == BOARD_IQ_RUNNING ? atomic_load(&s_dbm) : -127.0f;
}

uint32_t board_iq_restarts(void)
{
    return 0;
}
