/*
 * The simulator's stand-in for board_walkie.cpp: a synthetic PMR446 channel on
 * receive, and a transmitter that consumes the modulation at the real rate.
 *
 * The air is an FM carrier modulated by a 1 kHz "voice" and a CTCSS 67.0 Hz
 * tone, keyed on for 4 s and off for 6 s, over a noise floor. It goes through
 * the LR2021's own receiver code (components/board/pram/fm_rx.h) and reaches
 * the app as the board's FM16 does; AETHER_SIM_WALKIE_IQ=1 hands the I/Q over
 * instead, the board's fallback. AETHER_SIM_WALKIE=<s> shifts
 * the cycle by that many seconds, which is how a screenshot catches the keyed state;
 * AETHER_SIM_WALKIE_DCS=1 sends DCS 023 instead of the tone. That is enough to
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
#include "fm_rx.h"

#define IQ_RATE     125000
#define CHUNK_PAIRS 1000   /* 8 ms */

static pthread_t s_rx_th;
static atomic_bool s_rx_run, s_rx_alive;
static board_walkie_rx_sink s_sink;
static void *s_sink_ctx;
static atomic_bool s_fm;
static pthread_mutex_t s_pw_mu = PTHREAD_MUTEX_INITIALIZER;
static double s_pw_sum;
static uint32_t s_pw_n;

static void nap_us(long us)
{
    struct timespec ts = {us / 1000000, (us % 1000000) * 1000};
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
    const char *dcs = getenv("AETHER_SIM_WALKIE_DCS");
    const bool digital = dcs && atoi(dcs);
    static struct fm_rx fm;
    static int16_t ring[FM_RING_N], audio[FM_RING_N];
    struct fm_ring r = {ring, 0, 0, 0};
    memset(&fm, 0, sizeof fm);
    while (atomic_load(&s_rx_run)) {
        const double t = (double)n * CHUNK_PAIRS / IQ_RATE;
        const bool keyed = fmod(t + offset, 10.0) > 6.0;
        for (int i = 0; i < CHUNK_PAIRS; i++) {
            const double dt = 1.0 / IQ_RATE;
            tv += dt;
            double dev = 0;
            if (keyed) {
                double sub = sin(2 * M_PI * 67.0 * tv);
                if (digital) {      /* 023's word (sdrtrunk's table), 134.4 bit/s */
                    sub = 0x640E37 >> (22 - (int)fmod(tv * 134.4, 23)) & 1 ? 1 : -1;
                }
                dev = 2500.0 * (0.12 * sub + 0.5 * sin(2 * M_PI * 1000.0 * tv));
            }
            ph += 2 * M_PI * dev * dt;
            seed = seed * 1664525u + 1013904223u;
            const double nz1 = (double)((int)(seed >> 16) % 400 - 200);
            seed = seed * 1664525u + 1013904223u;
            const double nz2 = (double)((int)(seed >> 16) % 400 - 200);
            const double a = keyed ? 9000.0 : 0.0;
            iq[2 * i] = (int16_t)(a * cos(ph) + nz1);
            iq[2 * i + 1] = (int16_t)(a * sin(ph) + nz2);
        }
        if (atomic_load(&s_fm)) {
            fm_block(&fm, &r, iq, CHUNK_PAIRS);
            size_t k = 0;
            while (r.tail != r.head) {
                audio[k++] = r.buf[r.tail++ & (FM_RING_N - 1)];
            }
            pthread_mutex_lock(&s_pw_mu);
            s_pw_sum += (double)fm.pw_hi * 4294967296.0 + fm.pw_lo;
            s_pw_n += fm.pn;
            pthread_mutex_unlock(&s_pw_mu);
            fm.pw_hi = fm.pw_lo = fm.pn = 0;
            if (s_sink && k) {
                s_sink(BOARD_WALKIE_RX_FM16, (const uint8_t *)audio, k * 2, s_sink_ctx);
            }
        } else if (s_sink) {
            s_sink(BOARD_WALKIE_RX_IQ16, (const uint8_t *)iq, sizeof iq, s_sink_ctx);
        }
        n++;
        nap_us(8000);
    }
    return NULL;
}

bool board_walkie_available(void)
{
    return board_lora_spectrum_available() && board_audio_ready();
}

bool board_walkie_mesh_paused(void)
{
    return board_lora_lent_from_mesh();
}

bool board_walkie_rx_start(uint32_t hz, board_walkie_rx_sink sink, void *ctx)
{
    (void)hz;
    if (atomic_load(&s_rx_alive)) {
        return true;
    }
    s_sink = sink;
    s_sink_ctx = ctx;
    const char *iq = getenv("AETHER_SIM_WALKIE_IQ");
    atomic_store(&s_fm, !(iq && atoi(iq)));
    pthread_mutex_lock(&s_pw_mu);
    s_pw_sum = 0;
    s_pw_n = 0;
    pthread_mutex_unlock(&s_pw_mu);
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
    if (!atomic_load(&s_rx_alive)) {
        return;
    }
    atomic_store(&s_rx_run, false);
    pthread_join(s_rx_th, NULL);
    atomic_store(&s_rx_alive, false);
}

bool board_walkie_rx_running(void)
{
    return atomic_load(&s_rx_alive);
}

float board_walkie_rssi(void)
{
    return atomic_load(&s_rx_alive) ? -105.0f : -127.0f;
}

uint32_t board_walkie_rx_restarts(void)
{
    return 0;
}

bool board_walkie_rx_take_power(double *sum, uint32_t *n)
{
    if (!atomic_load(&s_fm)) {
        return false;
    }
    pthread_mutex_lock(&s_pw_mu);
    *sum = s_pw_sum;
    *n = s_pw_n;
    s_pw_sum = 0;
    s_pw_n = 0;
    pthread_mutex_unlock(&s_pw_mu);
    return true;
}

bool board_walkie_transmit(uint32_t hz, int dbm, board_walkie_tx_source src, void *ctx, volatile bool *keep,
    board_walkie_tx_stats_t *stats)
{
    (void)hz;
    (void)dbm;
    board_walkie_rx_stop();
    if (stats) {
        memset(stats, 0, sizeof *stats);
    }
    uint8_t buf[100];   /* 8 ms of bits at 100 kbps */
    uint32_t ms = 0;
    while (*keep) {
        src(buf, sizeof buf, ctx);
        nap_us(8000);
        ms += 8;
    }
    if (stats) {
        stats->air_ms = ms;
    }
    return true;
}
