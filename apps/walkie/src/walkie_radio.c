#include "walkie_radio.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "board.h"
#include "board_walkie.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "walkie_engine.h"

static const char *TAG = "walkie";

#define AUDIO_RATE WALKIE_AUDIO_RATE
#define IQ_RING    (128 * 1024)       /* bytes: 0.26 s of I/Q, 4.2 s of FM  */
#define IQ_CHUNK   4000               /* bytes = 1000 pairs = 8 ms          */
#define FM_CHUNK   312                /* bytes = 156 samples = 10 ms        */
/* Voice samples one chunk makes, either format. */
#define PCM_MAX                                                                                              \
    ((IQ_CHUNK / 4 * 16 / 125 > FM_CHUNK / 2 * 16 / 15 ? IQ_CHUNK / 4 * 16 / 125 : FM_CHUNK / 2 * 16 / 15) + \
        4)
#define MIC_RING     4096               /* mono samples                       */
#define TONE_HANG_MS 250
#define BEEP_SAMPLES 2400               /* 150 ms at 16 kHz                   */
#define BEEP_HZ      1000.0f
#define BEEP_AMP     6000.0f

static const int POWER_DBM[3] = {-5, 3, 9};

/* ----------------------------------------------------------------- state */

static walkie_cfg_t s_cfg;               /* written by the UI, read by tasks  */
static volatile bool s_open;
static volatile bool s_quit;
static volatile bool s_retune;

static uint8_t *s_iq;                    /* SPSC byte ring, sink -> DSP       */
static volatile board_walkie_rx_format_t s_fmt;   /* what the ring carries     */
static volatile uint32_t s_iq_wr, s_iq_rd;
static volatile uint32_t s_overflows;

static walkie_rx_t *s_rx;
static walkie_tx_t *s_tx;
static int16_t *s_mic;                   /* SPSC mono ring, mic -> TX         */
static volatile uint32_t s_mic_wr, s_mic_rd;

static TaskHandle_t s_dsp_task, s_tx_task, s_mic_task;
static SemaphoreHandle_t s_tx_sem, s_mic_sem;
static volatile bool s_dsp_done, s_tx_done, s_mic_done_exit;

static volatile bool s_pause_req;        /* TX asks DSP to give the radio up  */
static volatile bool s_dsp_parked;
static volatile bool s_ptt;
static volatile bool s_keep;             /* the board's "keep sending" flag   */
static volatile bool s_mic_run, s_mic_ready, s_mic_stopped;

static volatile int s_tx_state;
static volatile uint32_t s_tx_t0_ms;
static volatile uint32_t s_tx_ms;
static volatile bool s_timed_out, s_tx_failed;
static volatile float s_tx_level;

static volatile bool s_radio_ok, s_gate, s_sq_open;
static volatile float s_level_db, s_floor_db;
static volatile int s_heard;

/* Source-callback state (TX task only). */
static int s_phase;                      /* 0 voice, 1 roger beep, 2 tail     */
static int s_beep_left;
static float s_beep_ph;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

int walkie_radio_power_dbm(int power)
{
    if (power < 0) {
        power = 0;
    }
    if (power > 2) {
        power = 2;
    }
    return POWER_DBM[power];
}

/* ------------------------------------------------------- receive ring */

/* Runs on the board's receiving task: copy and leave. The format is set before
 * the bytes it describes are published. */
static void iq_sink(board_walkie_rx_format_t fmt, const uint8_t *data, size_t bytes, void *ctx)
{
    (void)ctx;
    if (fmt != s_fmt) {
        s_fmt = fmt;
    }
    const uint32_t wr = s_iq_wr;
    const uint32_t rd = __atomic_load_n(&s_iq_rd, __ATOMIC_ACQUIRE);
    if (bytes > IQ_RING - (wr - rd)) {
        s_overflows++;
        return;
    }
    const uint32_t at = wr & (IQ_RING - 1);
    const size_t first = bytes < IQ_RING - at ? bytes : IQ_RING - at;
    memcpy(s_iq + at, data, first);
    if (first < bytes) {
        memcpy(s_iq, data + first, bytes - first);
    }
    __atomic_store_n(&s_iq_wr, wr + (uint32_t)bytes, __ATOMIC_RELEASE);
}

/* Whole samples of the ring's format: 4-byte pairs or 2-byte audio. */
static size_t iq_take(uint8_t *dst, size_t want, size_t unit)
{
    const uint32_t rd = s_iq_rd;
    const uint32_t wr = __atomic_load_n(&s_iq_wr, __ATOMIC_ACQUIRE);
    size_t have = wr - rd;
    if (have > want) {
        have = want;
    }
    have -= have % unit;
    if (!have) {
        return 0;
    }
    const uint32_t at = rd & (IQ_RING - 1);
    const size_t first = have < IQ_RING - at ? have : IQ_RING - at;
    memcpy(dst, s_iq + at, first);
    if (first < have) {
        memcpy(dst + first, s_iq, have - first);
    }
    __atomic_store_n(&s_iq_rd, rd + (uint32_t)have, __ATOMIC_RELEASE);
    return have;
}

/* ------------------------------------------------------------- the DSP */

static void rx_begin(bool *audio_ok)
{
    walkie_rx_init(s_rx);
    s_iq_rd = s_iq_wr = 0;
    s_fmt = BOARD_WALKIE_RX_FM16;
    s_radio_ok = board_walkie_rx_start(walkie_channel_hz(s_cfg.channel), iq_sink, NULL);
    if (!board_audio_play_open()) {
        *audio_ok = board_audio_play_start(AUDIO_RATE);
    } else {
        *audio_ok = true;
    }
}

static void rx_end(void)
{
    board_walkie_rx_stop();
    s_radio_ok = false;
    if (board_audio_play_open()) {
        board_audio_play_stop();
    }
}

/* Hands the radio back while another user holds it, then waits to be resumed. */
static void dsp_park(bool *started)
{
    if (*started) {
        rx_end();
        *started = false;
    }
    s_dsp_parked = true;
    while (s_pause_req && !s_quit) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    s_dsp_parked = false;
}

/* Feeds the chip's power readings to the receiver; false when this pass had none. */
static bool fm_power(void)
{
    double sum;
    uint32_t pn = 0;
    if (board_walkie_rx_take_power(&sum, &pn) && pn) {
        walkie_rx_add_power(s_rx, sum, pn);
    }
    /* The power comes once a poll and the audio in passes: a pass with
     * none keeps the last reading rather than read as silence. */
    return pn != 0;
}

/* Ramps the gain toward the gate, 5 ms end to end, and writes the samples as stereo. */
static float fade_to_stereo(const int16_t *pcm, int16_t *stereo, size_t n, float gain, bool gate)
{
    const float target = gate ? 1.0f : 0.0f;
    for (size_t i = 0; i < n; i++) {
        const float step = 1.0f / 80.0f;      /* 5 ms fade, no clicks */
        float delta;
        if (gain < target) {
            delta = step;
        } else if (gain > target) {
            delta = -step;
        } else {
            delta = 0.0f;
        }
        gain += delta;
        if (gain < 0.0f) {
            gain = 0.0f;
        }
        if (gain > 1.0f) {
            gain = 1.0f;
        }
        const int16_t s = (int16_t)((float)pcm[i] * gain);
        stereo[2 * i] = s;
        stereo[2 * i + 1] = s;
    }
    return gain;
}

typedef struct {
    walkie_squelch_t sq;
    board_walkie_rx_format_t fmt;
    float p;
    bool p_valid;
    bool started;
    bool audio_ok;
    float gain;
    float smooth;
    uint32_t tone_until;
    uint32_t last_try;
} dsp_state_t;
/* The radio may be busy elsewhere (Meshtastic's own claim, another lend):
 * try again once a second rather than spin. True once receiving. */
static bool dsp_start(dsp_state_t *st)
{
    if (now_ms() - st->last_try < 1000 && st->last_try) {
        vTaskDelay(pdMS_TO_TICKS(20));
        return false;
    }
    st->last_try = now_ms();
    rx_begin(&st->audio_ok);
    walkie_squelch_init(&st->sq);
    st->gain = 0.0f;
    st->smooth = -120.0f;
    st->fmt = BOARD_WALKIE_RX_FM16;
    st->p_valid = false;
    st->started = s_radio_ok;
    if (!st->started && board_audio_play_open()) {
        board_audio_play_stop();
    }
    return st->started;
}
/* The chip's receiver gave way to the I/Q stream: what the ring holds is
 * the other format from here on. */
static void dsp_follow_format(dsp_state_t *st)
{
    if (s_fmt == st->fmt) {
        return;
    }
    st->fmt = s_fmt;
    walkie_rx_init(s_rx);
    st->p_valid = false;
    __atomic_store_n(&s_iq_rd, __atomic_load_n(&s_iq_wr, __ATOMIC_ACQUIRE), __ATOMIC_RELEASE);
    ESP_LOGI(TAG, "receiving %s", st->fmt == BOARD_WALKIE_RX_FM16 ? "FM" : "I/Q");
}
/* The voice branch has the sub-audible code filtered out, and a voice peak
 * can make the detector blink, so a match is held for a moment. */
static bool dsp_gate(dsp_state_t *st, bool open, int heard, const walkie_cfg_t *cfg, uint32_t t)
{
    if (!open) {
        st->tone_until = 0;
        return false;
    }
    if (cfg->squelch <= 0 || !cfg->code) {
        return true;
    }
    if (heard == cfg->code) {
        st->tone_until = t + TONE_HANG_MS;
    }
    return (int32_t)(st->tone_until - t) > 0;
}
/* One block of received samples to the speaker, through the squelch. */
static void dsp_block(
    dsp_state_t *st, const uint8_t *blk, size_t got, int16_t *pcm, size_t pcm_max, int16_t *stereo)
{
    size_t n;
    bool measured = true;
    if (st->fmt == BOARD_WALKIE_RX_FM16) {
        measured = fm_power();
        n = walkie_rx_process_fm(s_rx, (const int16_t *)blk, got / 2, pcm, pcm_max);
    } else {
        n = walkie_rx_process(s_rx, (const int16_t *)blk, got / 4, pcm, pcm_max);
    }
    if (measured) {
        st->p = walkie_rx_power_db(s_rx);
        st->p_valid = true;
    }
    if (!st->p_valid) {
        return; /* the squelch starts from a reading */
    }
    const uint32_t t = now_ms();
    const walkie_cfg_t cfg = s_cfg;
    const bool open = walkie_squelch_update(&st->sq, st->p, cfg.squelch, t);
    const int heard = walkie_rx_code_heard(s_rx);
    const bool gate = dsp_gate(st, open, heard, &cfg, t);
    s_sq_open = open;
    s_gate = gate;
    s_heard = heard;
    s_floor_db = st->sq.floor_db;
    st->smooth = st->smooth < -119.0f ? st->p : st->smooth + 0.3f * (st->p - st->smooth);
    s_level_db = st->smooth;

    st->gain = fade_to_stereo(pcm, stereo, n, st->gain, gate);
    if (st->audio_ok) {
        board_audio_play_write(stereo, n * 4);
    } else {
        vTaskDelay(pdMS_TO_TICKS((n * 1000 + AUDIO_RATE - 1) / AUDIO_RATE));
    }
}
static void dsp_task(void *arg)
{
    (void)arg;
    static uint8_t blk[IQ_CHUNK];
    static int16_t pcm[PCM_MAX];
    static int16_t stereo[2 * PCM_MAX];
    static dsp_state_t st;
    st = (dsp_state_t){.fmt = BOARD_WALKIE_RX_FM16, .p = -120.0f, .smooth = -120.0f};
    walkie_squelch_init(&st.sq);

    while (!s_quit) {
        if (s_pause_req) {
            dsp_park(&st.started);
            continue;
        }
        if (s_retune && st.started) {
            rx_end();
            st.started = false;
        }
        s_retune = false;
        if (!st.started && !dsp_start(&st)) {
            continue;
        }
        dsp_follow_format(&st);
        const bool fm = st.fmt == BOARD_WALKIE_RX_FM16;
        /* FM: 10 ms of audio a pass, so the squelch runs at the I/Q pace. */
        const size_t got = iq_take(blk, fm ? FM_CHUNK : IQ_CHUNK, fm ? 2 : 4);
        if (!got) {
            vTaskDelay(pdMS_TO_TICKS(2));
            continue;
        }
        dsp_block(&st, blk, got, pcm, sizeof pcm / sizeof pcm[0], stereo);
    }

    if (st.started) {
        rx_end();
    }
    s_dsp_done = true;
    vTaskDelete(NULL);
}

/* -------------------------------------------------------- the microphone */

static void mic_task(void *arg)
{
    (void)arg;
    static int16_t stereo[256];
    while (!s_quit) {
        xSemaphoreTake(s_mic_sem, portMAX_DELAY);
        if (s_quit) {
            break;
        }
        s_mic_stopped = false;
        s_mic_ready = board_audio_rec_start(AUDIO_RATE);
        s_mic_wr = s_mic_rd = 0;
        while (s_mic_ready && s_mic_run) {
            const size_t bytes = board_audio_rec_read(stereo, sizeof stereo);
            if (!bytes) {
                vTaskDelay(1);
                continue;
            }
            const size_t frames = bytes / 4;
            float peak = 0.0f;
            uint32_t wr = s_mic_wr;
            for (size_t i = 0; i < frames; i++) {
                const int16_t m = (int16_t)(((int)stereo[2 * i] + (int)stereo[2 * i + 1]) / 2);
                const float a = fabsf((float)m) / 32768.0f;
                if (a > peak) {
                    peak = a;
                }
                if (wr - __atomic_load_n(&s_mic_rd, __ATOMIC_ACQUIRE) < MIC_RING) {
                    s_mic[wr & (MIC_RING - 1)] = m;
                    wr++;
                }
            }
            __atomic_store_n(&s_mic_wr, wr, __ATOMIC_RELEASE);
            s_tx_level = peak > s_tx_level ? peak : s_tx_level * 0.8f + peak * 0.2f;
        }
        if (s_mic_ready) {
            board_audio_rec_stop();
        }
        s_mic_ready = false;
        s_mic_stopped = true;
    }
    s_mic_done_exit = true;
    vTaskDelete(NULL);
}

/* ------------------------------------------------------------ transmitting */

static size_t mic_take(int16_t *dst, size_t max)
{
    const uint32_t rd = s_mic_rd;
    const uint32_t wr = __atomic_load_n(&s_mic_wr, __ATOMIC_ACQUIRE);
    size_t have = wr - rd;
    if (have > max) {
        have = max;
    }
    for (size_t i = 0; i < have; i++) {
        dst[i] = s_mic[(rd + i) & (MIC_RING - 1)];
    }
    __atomic_store_n(&s_mic_rd, rd + (uint32_t)have, __ATOMIC_RELEASE);
    return have;
}

/* Called by board_walkie_transmit() from the TX task, ~every millisecond,
 * for as many bytes as the radio's FIFO has room for. */
static void tx_source(uint8_t *dst, size_t n, void *ctx)
{
    (void)ctx;
    if (s_tx_state != WALKIE_TX_ON_AIR) {
        s_tx_state = WALKIE_TX_ON_AIR;
    }
    const int need = (int)((n * 128 + 99) / 100) + 2;

    const uint32_t el = now_ms() - s_tx_t0_ms;
    s_tx_ms = el;
    const walkie_cfg_t cfg = s_cfg;
    const bool over = cfg.timeout_s && el > (uint32_t)cfg.timeout_s * 1000u;
    if (s_phase == 0 && (!s_ptt || over)) {
        if (over) {
            s_timed_out = true;
        }
        if (cfg.roger && !over) {
            s_phase = 1;
            s_beep_left = BEEP_SAMPLES;
            s_beep_ph = 0;
        } else {
            s_phase = 2;
        }
    }

    int16_t blk[160];
    while (walkie_tx_queued(s_tx) < need) {
        size_t k = 0;
        if (s_phase == 0) {
            k = mic_take(blk, sizeof blk / sizeof blk[0]);
        } else if (s_phase == 1) {
            k = s_beep_left < 160 ? (size_t)s_beep_left : 160;
            for (size_t i = 0; i < k; i++) {
                const float env = fminf(
                    1.0f, fminf((float)(BEEP_SAMPLES - s_beep_left + (int)i), (float)(s_beep_left - (int)i)) /
                              80.0f);
                blk[i] = (int16_t)(BEEP_AMP * env * sinf(s_beep_ph));
                s_beep_ph += 6.2831853f * BEEP_HZ / (float)AUDIO_RATE;
                if (s_beep_ph > 6.2831853f) {
                    s_beep_ph -= 6.2831853f;
                }
            }
            s_beep_left -= (int)k;
            if (s_beep_left <= 0) {
                s_phase = 2;
            }
        } else {
            break;
        }
        if (!k) {
            break;
        }
        walkie_tx_push(s_tx, blk, k);
    }
    if (s_phase == 2) {
        __atomic_store_n(&s_mic_rd, s_mic_wr, __ATOMIC_RELAXED);
        if (walkie_tx_queued(s_tx) == 0 && walkie_tx_finish(s_tx)) {
            s_keep = false;
        }
    }
    walkie_tx_pull(s_tx, dst, n);
}

static void run_tx(void)
{
    const walkie_cfg_t cfg = s_cfg;
    s_timed_out = false;
    s_tx_failed = false;
    s_tx_level = 0.0f;
    s_tx_ms = 0;
    s_tx_t0_ms = now_ms();
    s_tx_state = WALKIE_TX_PREPARING;

    s_pause_req = true;
    for (int i = 0; i < 600 && !s_dsp_parked; i++) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    bool ok = s_dsp_parked;

    if (ok) {
        walkie_tx_init(s_tx, cfg.code);
        /* V1's ES8311 already scales its ADC by 30 dB (board_audio_rec_start),
         * 12 dB above the 18 dB the engine's default gain of 4 was set
         * against. Measured on V1: the same speech reads +12.6 dB at 30 dB.
         * Unity here keeps the deviation that was field-tested against
         * analogue radios. */
        if (board_info()->target == BOARD_TARGET_T_DISPLAY_P4) {
            walkie_tx_set_gain(s_tx, 1.0f);
        }
        s_mic_run = true;
        s_mic_ready = false;
        xSemaphoreGive(s_mic_sem);
        for (int i = 0; i < 300 && !s_mic_ready; i++) {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
        ok = s_mic_ready;
    }
    if (ok) {
        s_phase = 0;
        s_keep = true;
        __atomic_store_n(&s_mic_rd, s_mic_wr, __ATOMIC_RELAXED);   /* no old speech */
        /* The 300 ms the codec takes to settle already ran on the clock. */
        s_tx_t0_ms = now_ms();
        board_walkie_tx_stats_t st;
        ok = board_walkie_transmit(
            walkie_channel_hz(cfg.channel), walkie_radio_power_dbm(cfg.power), tx_source, NULL, &s_keep, &st);
    }
    s_mic_run = false;
    for (int i = 0; i < 400 && !s_mic_stopped && s_mic_ready; i++) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    s_tx_failed = !ok;
    s_tx_state = WALKIE_TX_NONE;
    s_pause_req = false;
}

static void tx_task(void *arg)
{
    (void)arg;
    while (!s_quit) {
        xSemaphoreTake(s_tx_sem, portMAX_DELAY);
        if (s_quit) {
            break;
        }
        if (s_ptt) {
            run_tx();
        }
    }
    s_tx_done = true;
    vTaskDelete(NULL);
}

/* ---------------------------------------------------------------- public */

bool walkie_radio_open(const walkie_cfg_t *cfg)
{
    if (s_open || !board_walkie_available()) {
        return false;
    }
    s_cfg = *cfg;
    s_iq = heap_caps_malloc(IQ_RING, MALLOC_CAP_SPIRAM);
    s_mic = heap_caps_malloc(MIC_RING * sizeof(int16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    s_rx = malloc(sizeof *s_rx);
    s_tx = malloc(sizeof *s_tx);
    s_tx_sem = xSemaphoreCreateBinary();
    s_mic_sem = xSemaphoreCreateBinary();
    if (!s_iq || !s_mic || !s_rx || !s_tx || !s_tx_sem || !s_mic_sem) {
        goto fail;
    }

    s_quit = s_retune = s_pause_req = s_dsp_parked = s_ptt = s_keep = false;
    s_dsp_done = s_tx_done = s_mic_done_exit = false;
    s_tx_state = WALKIE_TX_NONE;
    s_timed_out = s_tx_failed = false;
    s_overflows = 0;
    s_radio_ok = s_gate = s_sq_open = false;
    s_level_db = -120.0f;
    s_floor_db = -120.0f;
    s_heard = 0;
    s_tx_level = 0.0f;

    /* The DSP task stays below LVGL (4) on core 0: it must never make the UI
     * wait, and core 1's idle time belongs to the board's I/Q stream task. */
    if (xTaskCreatePinnedToCore(dsp_task, "walkie_dsp", 8192, NULL, 3, &s_dsp_task, 0) != pdPASS) {
        goto fail;
    }
    if (xTaskCreatePinnedToCore(tx_task, "walkie_tx", 6144, NULL, 5, &s_tx_task, 1) != pdPASS) {
        s_quit = true;
        while (!s_dsp_done) {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
        goto fail;
    }
    if (xTaskCreatePinnedToCore(mic_task, "walkie_mic", 4096, NULL, 5, &s_mic_task, 1) != pdPASS) {
        s_quit = true;
        xSemaphoreGive(s_tx_sem);
        while (!s_dsp_done || !s_tx_done) {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
        goto fail;
    }
    s_open = true;
    ESP_LOGI(TAG, "open: channel %d", cfg->channel);
    return true;

fail:
    free(s_iq);
    s_iq = NULL;
    free(s_mic);
    s_mic = NULL;
    free(s_rx);
    s_rx = NULL;
    free(s_tx);
    s_tx = NULL;
    return false;
}

void walkie_radio_close(void)
{
    if (!s_open) {
        return;
    }
    s_ptt = false;
    s_quit = true;
    s_mic_run = false;
    xSemaphoreGive(s_tx_sem);
    xSemaphoreGive(s_mic_sem);
    s_pause_req = false;
    for (int i = 0; i < 600 && !(s_dsp_done && s_tx_done && s_mic_done_exit); i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    s_open = false;
    free(s_iq);
    s_iq = NULL;
    free(s_mic);
    s_mic = NULL;
    free(s_rx);
    s_rx = NULL;
    free(s_tx);
    s_tx = NULL;
    vSemaphoreDelete(s_tx_sem);
    vSemaphoreDelete(s_mic_sem);
    ESP_LOGI(TAG, "closed");
}

void walkie_radio_configure(const walkie_cfg_t *cfg)
{
    if (!s_open) {
        return;
    }
    if (cfg->channel != s_cfg.channel) {
        s_retune = true;
    }
    s_cfg = *cfg;
}

bool walkie_radio_ptt(bool down)
{
    if (!s_open) {
        return false;
    }
    if (down) {
        if (s_ptt || s_tx_state != WALKIE_TX_NONE) {
            return false;
        }
        s_ptt = true;
        xSemaphoreGive(s_tx_sem);
    } else {
        s_ptt = false;
    }
    return true;
}

void walkie_radio_status(walkie_status_t *o)
{
    memset(o, 0, sizeof *o);
    if (!s_open) {
        return;
    }
    o->radio_ok = s_radio_ok;
    o->open = s_sq_open;
    o->audible = s_gate;
    o->mesh_paused = board_walkie_mesh_paused();
    o->level_db = s_level_db;
    o->floor_db = s_floor_db;
    o->heard = s_heard;
    o->tx = (walkie_tx_state_t)s_tx_state;
    o->tx_ms = s_tx_state ? now_ms() - s_tx_t0_ms : 0;
    o->tx_level = s_tx_level;
    o->timed_out = s_timed_out;
    o->tx_failed = s_tx_failed;
    o->overflows = s_overflows;
}
