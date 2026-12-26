/*
 * The simulator's stand-in for the LR2021 as an FM receiver (board_fm.h): a
 * made-up band (fm_air.h) at the rate the chip hands it over, so the
 * demodulator, RDS and the search above it are the firmware's own.
 *
 * With AETHER_SIM_LORA=lr2021 on V1, or as V2 and the AIR. A clear one, one
 * whose name turns, a noisy one, one without RDS and one whose clock is off;
 * AETHER_SIM_FM=empty leaves nothing on the air, =fail makes the radio refuse.
 */
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "board.h"
#include "board_fm.h"
#include "fm_air.h"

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

static pthread_t s_thread;
static bool s_joinable;
static atomic_bool s_run;
static atomic_uint s_want;
static _Atomic(board_fm_state_t) s_state;
static board_fm_sink s_sink;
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
        atomic_store(&s_state, BOARD_FM_FAILED);
        return NULL;
    }
    fm_air_t a = {
        .stations = BAND, .n = is("empty") ? 0 : (int)(sizeof BAND / sizeof BAND[0]), .noise = 3, .seed = 9};
    int8_t iq[2 * PAIRS];
    uint32_t hz = 0;
    struct timespec due;
    clock_gettime(CLOCK_MONOTONIC, &due);
    while (atomic_load(&s_run)) {
        const uint32_t want = atomic_load(&s_want);
        const bool first = want != hz;
        if (first) {
            hz = want;
            fm_air_tune(&a, hz);
            atomic_store(&s_state, BOARD_FM_RUNNING);
        }
        fm_air_read(&a, iq, PAIRS);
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

bool board_fm_available(void)
{
    return board_lora_spectrum_available();
}

bool board_fm_start(uint32_t hz, board_fm_sink sink, void *ctx)
{
    board_fm_stop();
    s_sink = sink;
    s_ctx = ctx;
    atomic_store(&s_want, hz);
    atomic_store(&s_run, true);
    atomic_store(&s_state, BOARD_FM_STARTING);
    s_joinable = pthread_create(&s_thread, NULL, air, NULL) == 0;
    return s_joinable;
}

void board_fm_tune(uint32_t hz)
{
    atomic_store(&s_want, hz);
}

void board_fm_stop(void)
{
    atomic_store(&s_run, false);
    if (s_joinable) {
        pthread_join(s_thread, NULL);
        s_joinable = false;
    }
    atomic_store(&s_state, BOARD_FM_OFF);
}

board_fm_state_t board_fm_state(void)
{
    return atomic_load(&s_state);
}

uint32_t board_fm_restarts(void)
{
    return 0;
}
