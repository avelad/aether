/*
 * The simulator's stand-in for board_walkie.cpp: a synthetic PMR446 channel on
 * receive, and a transmitter that consumes the modulation at the real rate.
 *
 * The air is an FM carrier modulated by a 1 kHz "voice" and a CTCSS 67.0 Hz
 * tone, keyed on for 4 s and off for 6 s, over a noise floor. AETHER_SIM_WALKIE=<s> shifts
 * the cycle by that many seconds, which is how a screenshot catches the keyed state. That is enough to
 * walk the squelch, the tone gate and the whole screen without a radio.
 */
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "board.h"
#include "board_walkie.h"

#define IQ_RATE 125000
#define CHUNK_PAIRS 1000   /* 8 ms */

static pthread_t s_rx_th;
static atomic_bool s_rx_run, s_rx_alive;
static board_walkie_rx_sink s_sink;
static void *s_sink_ctx;

static void nap_us(long us)
{
    struct timespec ts = { us / 1000000, (us % 1000000) * 1000 };
    nanosleep(&ts, NULL);
}

static void *rx_main(void *arg)
{
    (void)arg;
    static int16_t iq[CHUNK_PAIRS * 2];
    double ph = 0, tv = 0;
    uint32_t seed = 1, n = 0;
    const char *shift = getenv("AETHER_SIM_WALKIE");
    const double offset = shift ? atof(shift) : 0.0;
    while (atomic_load(&s_rx_run)) {
        const double t = (double)n * CHUNK_PAIRS / IQ_RATE;
        const bool keyed = fmod(t + offset, 10.0) > 6.0;
        for (int i = 0; i < CHUNK_PAIRS; i++) {
            const double dt = 1.0 / IQ_RATE;
            tv += dt;
            double dev = 0;
            if (keyed) dev = 2500.0 * (0.12 * sin(2 * M_PI * 67.0 * tv) + 0.5 * sin(2 * M_PI * 1000.0 * tv));
            ph += 2 * M_PI * dev * dt;
            seed = seed * 1664525u + 1013904223u;
            const double nz1 = (double)((int)(seed >> 16) % 400 - 200);
            seed = seed * 1664525u + 1013904223u;
            const double nz2 = (double)((int)(seed >> 16) % 400 - 200);
            const double a = keyed ? 9000.0 : 0.0;
            iq[2 * i] = (int16_t)(a * cos(ph) + nz1);
            iq[2 * i + 1] = (int16_t)(a * sin(ph) + nz2);
        }
        if (s_sink) s_sink((const uint8_t *)iq, sizeof iq, s_sink_ctx);
        n++;
        nap_us(8000);
    }
    return NULL;
}

bool board_walkie_available(void)
{
    return board_lora_spectrum_available() && board_audio_ready();
}

bool board_walkie_mesh_paused(void) { return board_lora_lent_from_mesh(); }

bool board_walkie_rx_start(uint32_t hz, board_walkie_rx_sink sink, void *ctx)
{
    (void)hz;
    if (atomic_load(&s_rx_alive)) return true;
    s_sink = sink;
    s_sink_ctx = ctx;
    atomic_store(&s_rx_run, true);
    if (pthread_create(&s_rx_th, NULL, rx_main, NULL) != 0) {
        atomic_store(&s_rx_run, false);
        return false;
    }
    atomic_store(&s_rx_alive, true);
    return true;
}

void board_walkie_rx_stop(void)
{
    if (!atomic_load(&s_rx_alive)) return;
    atomic_store(&s_rx_run, false);
    pthread_join(s_rx_th, NULL);
    atomic_store(&s_rx_alive, false);
}

bool board_walkie_rx_running(void) { return atomic_load(&s_rx_alive); }

float board_walkie_rssi(void) { return atomic_load(&s_rx_alive) ? -105.0f : -127.0f; }

uint32_t board_walkie_rx_restarts(void) { return 0; }

bool board_walkie_transmit(uint32_t hz, int dbm, board_walkie_tx_source src, void *ctx,
                           volatile bool *keep, board_walkie_tx_stats_t *stats)
{
    (void)hz;
    (void)dbm;
    board_walkie_rx_stop();
    if (stats) memset(stats, 0, sizeof *stats);
    uint8_t buf[100];   /* 8 ms of bits at 100 kbps */
    uint32_t ms = 0;
    while (*keep) {
        src(buf, sizeof buf, ctx);
        nap_us(8000);
        ms += 8;
    }
    if (stats) stats->air_ms = ms;
    return true;
}
