/* os_fm.h: the radio's stream in, sound out, and the search. docs/apps/FM.md. */
#include "os_fm.h"

#include <math.h>
#include <stdatomic.h>
#include <string.h>

#include "board.h"
#include "board_iq.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "fm_demod.h"
#include "fm_rds.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "os_audio.h"
#include "os_nowplaying.h"

static const char *TAG = "os_fm";

/* Three tasks. The board's fills the I/Q ring on core 1; the worker empties it,
 * demodulates and keeps the state; the speaker's is fed from the sound ring.
 * The worker's priority is under everything that has a deadline: the rings hold
 * 130 ms before it and SOUND_AHEAD after it. */
#define WORK_PRIO  5
#define SPEAK_PRIO 18
#define TASK_CORE  0

#define IQ_RING     65536u /* bytes */
#define SOUND_RING  16384u /* samples, 341 ms */
#define SOUND_AHEAD 7200u  /* 150 ms */
#define SOUND_SLACK 480u
#define SPEAK_CHUNK 480u   /* 10 ms */
#define FADE        240u   /* 5 ms */

#define CHUNK_BYTES 2560u
#define PILOT_EVERY 50    /* pilot windows, half a second */
#define PILOT_GOOD  20.0f
#define PILOT_WEAK  10.0f
#define START_MS    12000
#define RADIO_GAIN  10 /* the chip's step, fixed: its AGC moves in the middle of a sound */

/* The search. */
#define SCAN_LOOK_WINDOWS 6      /* 60 ms: enough to know there is nothing */
#define SCAN_NOTHING_DB   7.0f
#define SCAN_WINDOWS      22
#define SCAN_PILOT_DB     12.0f
#define SCAN_OFF_HZ       50000.0f
#define SCAN_STEP_MS      2500
#define SCAN_NAME_MS      5000
#define SCAN_NO_RDS_MS    1500

typedef enum {
    DO_NOTHING = 0,
    DO_PLAY,
    DO_SCAN,
} job_t;

typedef struct {
    fm_demod_t demod; /* first: it wants 16-byte alignment */
    fm_rds_t rds;
    int16_t audio[FM_AUDIO_MAX(CHUNK_BYTES)];
    int16_t bits[FM_RDS_MAX(CHUNK_BYTES)];
    uint8_t *iq;
    int16_t *sound;
    uint32_t seen;    /* the last mark taken */
    uint32_t hz;      /* what the ring holds */
    uint32_t rds_rev; /* the last one published */
} work_t;

static SemaphoreHandle_t s_mu; /* the state below, and the worker's life */
static TaskHandle_t s_worker;
static work_t *s_w;
static os_fm_status_t s_st;
static EXT_RAM_BSS_ATTR os_fm_station_t s_found[OS_FM_FOUND_MAX];
static int8_t s_levels[OS_FM_STEPS];

static _Atomic(job_t) s_job;
static atomic_uint_fast32_t s_want_hz;

/* The I/Q ring: one writer, one reader. A mark says where a new station (or a
 * stream set up again) begins; what is before it is of no use any more. */
static atomic_uint_fast32_t s_iq_in, s_iq_out;
static atomic_uint_fast32_t s_mark, s_mark_at, s_mark_hz;

/* The sound ring, the same way. `s_sound_go` opens the tap once per station. */
static atomic_uint_fast32_t s_snd_in, s_snd_out;
static atomic_bool s_speak, s_speaking, s_has_sound;
static atomic_bool s_flush;

/* ------------------------------------------------------------------- rings */

static void iq_sink(const int8_t *iq, size_t bytes, uint32_t hz, bool first, void *ctx)
{
    (void)ctx;
    const uint32_t in = (uint32_t)atomic_load_explicit(&s_iq_in, memory_order_relaxed);
    if (first) {
        atomic_store(&s_mark_at, in);
        atomic_store(&s_mark_hz, hz);
        atomic_fetch_add(&s_mark, 1);
    }
    if (in - (uint32_t)atomic_load(&s_iq_out) + bytes > IQ_RING) {
        return; /* the worker is late: a click, not a wrong sample order */
    }
    const uint32_t at = in % IQ_RING;
    const size_t to_end = IQ_RING - at;
    const size_t head = bytes < to_end ? bytes : to_end;
    memcpy(s_w->iq + at, iq, head);
    memcpy(s_w->iq, iq + head, bytes - head);
    atomic_store(&s_iq_in, in + (uint32_t)bytes);
}

static void sound_put(work_t *w, const int16_t *pcm, size_t n)
{
    const uint32_t in = (uint32_t)atomic_load_explicit(&s_snd_in, memory_order_relaxed);
    if (in - (uint32_t)atomic_load(&s_snd_out) + n > SOUND_RING) {
        return; /* nobody is taking it: an alarm has the speaker */
    }
    for (size_t i = 0; i < n; i++) {
        w->sound[(in + i) % SOUND_RING] = pcm[i];
    }
    atomic_store(&s_snd_in, in + (uint32_t)n);
}

/* ----------------------------------------------------------------- speaker */

/* Ten milliseconds. The radio's crystal and the codec's are two, a few parts in
 * a million apart: one sample more or less now and then keeps the ring at its
 * mark. */
static void speak_chunk(const int16_t *sound, int16_t *out, bool fade_in)
{
    const uint32_t from = (uint32_t)atomic_load(&s_snd_out);
    const uint32_t have = (uint32_t)atomic_load(&s_snd_in) - from;
    uint32_t take = SPEAK_CHUNK;
    if (have > SOUND_AHEAD + SOUND_SLACK) {
        take++;
    } else if (have < SOUND_AHEAD - SOUND_SLACK) {
        take--;
    }
    for (uint32_t i = 0; i < SPEAK_CHUNK; i++) {
        int32_t v = sound[(from + (i < take ? i : take - 1)) % SOUND_RING];
        if (fade_in && i < FADE) {
            v = v * (int32_t)i / (int32_t)FADE;
        }
        out[2 * i] = (int16_t)v;
        out[2 * i + 1] = (int16_t)v;
    }
    atomic_store(&s_snd_out, from + take);
}

/* From the last sample down to nothing, then silence. */
static void speak_silence(int16_t *out, int16_t last)
{
    memset(out, 0, sizeof *out * 2 * SPEAK_CHUNK);
    for (uint32_t i = 0; i < FADE; i++) {
        out[2 * i] = out[2 * i + 1] = (int16_t)(last * (int32_t)(FADE - i) / (int32_t)FADE);
    }
}

/* The codec open and ours, until it has to be given up. */
static void speak_run(const int16_t *sound, int16_t *out)
{
    bool flowing = false;
    int16_t last = 0;
    while (atomic_load(&s_speak) && !os_audio_alert_busy()) {
        if (atomic_exchange(&s_flush, false)) {
            atomic_store(&s_snd_out, atomic_load(&s_snd_in));
            flowing = false;
        }
        const uint32_t have = (uint32_t)atomic_load(&s_snd_in) - (uint32_t)atomic_load(&s_snd_out);
        const bool go = have >= (flowing ? SPEAK_CHUNK + 1 : SOUND_AHEAD);
        if (go) {
            speak_chunk(sound, out, !flowing);
        } else {
            speak_silence(out, last);
        }
        flowing = go;
        last = out[2 * SPEAK_CHUNK - 1];
        if (!board_audio_play_write(out, sizeof *out * 2 * SPEAK_CHUNK)) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
}

/* The stack in main internal memory, or in PSRAM: a plain xTaskCreate may put it
 * in LP RAM, where each access is many times slower. */
static bool task_new(
    TaskFunction_t fn, const char *name, uint32_t stack, void *arg, int prio, TaskHandle_t *out)
{
    static const uint32_t CAPS[] = {MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA, MALLOC_CAP_SPIRAM};
    for (size_t i = 0; i < sizeof CAPS / sizeof CAPS[0]; i++) {
        if (xTaskCreatePinnedToCoreWithCaps(fn, name, stack, arg, prio, out, TASK_CORE, CAPS[i]) == pdPASS) {
            return true;
        }
    }
    return false;
}

static void speak_task(void *arg)
{
    const int16_t *sound = arg;
    int16_t *out = heap_caps_malloc(sizeof *out * 2 * SPEAK_CHUNK, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    while (out && atomic_load(&s_speak)) {
        /* Whoever has the codec keeps it: an alarm until it is answered, Music
         * for the moment it takes to stop. */
        if (os_audio_alert_busy() || board_audio_play_open() || !board_audio_play_start(FM_AUDIO_HZ)) {
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        atomic_store(&s_flush, true); /* what piled up meanwhile is old */
        atomic_store(&s_has_sound, true);
        speak_run(sound, out);
        atomic_store(&s_has_sound, false);
        /* An alarm opens the codec over whoever has it and closes it when it
         * ends: closing it here would silence the alarm. */
        if (!os_audio_alert_busy()) {
            board_audio_play_stop();
        }
    }
    heap_caps_free(out);
    atomic_store(&s_speaking, false);
    vTaskDeleteWithCaps(NULL);
}

static void speaker_start(work_t *w)
{
    atomic_store(&s_speak, true);
    atomic_store(&s_speaking, true);
    if (!task_new(speak_task, "fm_speak", 4096, w->sound, SPEAK_PRIO, NULL)) {
        atomic_store(&s_speaking, false);
        ESP_LOGE(TAG, "no memory for the speaker's task");
    }
}

static void speaker_stop(void)
{
    atomic_store(&s_speak, false);
    while (atomic_load(&s_speaking)) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

/* ------------------------------------------------------------------ worker */

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static bool wanted(job_t job)
{
    return atomic_load(&s_job) == job;
}

/* Demodulates what has come in, one piece of the ring. False when there was
 * nothing. A new mark starts the station afresh; `w->hz` says which it is. */
static bool work_step(work_t *w)
{
    const uint32_t mark = (uint32_t)atomic_load(&s_mark);
    if (mark != w->seen) {
        w->seen = mark;
        atomic_store(&s_iq_out, atomic_load(&s_mark_at));
        const uint32_t hz = (uint32_t)atomic_load(&s_mark_hz);
        fm_demod_reset(&w->demod);
        atomic_store(&s_flush, true);
        if (hz != w->hz) {
            fm_rds_reset(&w->rds);
            w->hz = hz;
        }
    }
    const uint32_t out = (uint32_t)atomic_load(&s_iq_out);
    const uint32_t have = (uint32_t)atomic_load(&s_iq_in) - out;
    const uint32_t at = out % IQ_RING;
    uint32_t n = have < CHUNK_BYTES ? have : CHUNK_BYTES;
    n = n < IQ_RING - at ? n : IQ_RING - at;
    n &= ~1u;
    if (!n) {
        return false;
    }
    w->demod.audio_n = 0;
    w->demod.rds_n = 0;
    fm_demod_run(&w->demod, (const int8_t *)w->iq + at, n);
    atomic_store(&s_iq_out, out + n);
    fm_rds_run(&w->rds, w->bits, w->demod.rds_n);
    return true;
}

static bool radio_start(work_t *w, uint32_t hz)
{
    atomic_store(&s_iq_in, 0);
    atomic_store(&s_iq_out, 0);
    w->seen = (uint32_t)atomic_load(&s_mark);
    w->hz = 0;
    return board_iq_start(hz, RADIO_GAIN, iq_sink, NULL);
}

/* A figure every half second, so the screen moves without trembling. */
static void publish_signal(work_t *w)
{
    if (w->demod.windows < PILOT_EVERY) {
        return;
    }
    const float db = fm_demod_pilot_db(&w->demod);
    fm_demod_pilot_clear(&w->demod);
    os_fm_signal_t signal = OS_FM_SIGNAL_NONE;
    if (db >= PILOT_GOOD) {
        signal = OS_FM_SIGNAL_GOOD;
    } else if (db >= PILOT_WEAK) {
        signal = OS_FM_SIGNAL_WEAK;
    }
    xSemaphoreTake(s_mu, portMAX_DELAY);
    if (s_st.freq_hz == w->hz) {
        s_st.pilot_db = (int16_t)lrintf(db);
        s_st.signal = signal;
    }
    xSemaphoreGive(s_mu);
}

static void publish_words(work_t *w)
{
    if (w->rds.revision == w->rds_rev) {
        return;
    }
    w->rds_rev = w->rds.revision;
    xSemaphoreTake(s_mu, portMAX_DELAY);
    if (s_st.freq_hz == w->hz) {
        s_st.pty = w->rds.pty;
        strlcpy(s_st.name, w->rds.name, sizeof s_st.name);
        strlcpy(s_st.text, w->rds.text, sizeof s_st.text);
    }
    xSemaphoreGive(s_mu);
}

/* Until something else is wanted. False when the radio failed. */
static bool play(work_t *w)
{
    uint32_t hz = (uint32_t)atomic_load(&s_want_hz);
    if (!radio_start(w, hz)) {
        return false;
    }
    speaker_start(w);
    bool ok = true;
    uint32_t since = now_ms();
    while (ok && wanted(DO_PLAY)) {
        const uint32_t want = (uint32_t)atomic_load(&s_want_hz);
        if (want != hz) {
            hz = want;
            board_iq_tune(hz);
            atomic_store(&s_flush, true);
            since = now_ms();
        }
        if (!work_step(w)) {
            ok = board_iq_state() != BOARD_IQ_FAILED && (w->hz == hz || now_ms() - since < START_MS);
            vTaskDelay(pdMS_TO_TICKS(5));
            continue;
        }
        if (w->hz != hz) {
            continue; /* still the station before */
        }
        sound_put(w, w->audio, w->demod.audio_n);
        xSemaphoreTake(s_mu, portMAX_DELAY);
        if (s_st.state == OS_FM_STARTING && s_st.freq_hz == hz) {
            s_st.state = OS_FM_PLAYING;
        }
        xSemaphoreGive(s_mu);
        publish_signal(w);
        publish_words(w);
    }
    board_iq_stop();
    speaker_stop();
    return ok;
}

/* ------------------------------------------------------------------ search */

typedef struct {
    float pilot;
    float off_hz; /* how far from the middle of a station this step is */
} look_t;

static uint32_t step_hz(int step)
{
    return OS_FM_MIN_HZ + (uint32_t)step * OS_FM_STEP_HZ;
}

/* Works on the signal of `hz` until the demodulator has `windows` of it. False
 * when the radio gave up or the search is over. */
static bool look_wait(work_t *w, uint32_t hz, uint32_t windows)
{
    const uint32_t since = now_ms();
    while (w->hz != hz || w->demod.windows < windows) {
        if (!wanted(DO_SCAN) || board_iq_state() == BOARD_IQ_FAILED || now_ms() - since > START_MS) {
            return false;
        }
        if (!work_step(w)) {
            vTaskDelay(pdMS_TO_TICKS(2));
        }
    }
    return true;
}

static bool look(work_t *w, uint32_t hz, look_t *l)
{
    board_iq_tune(hz);
    if (!look_wait(w, hz, SCAN_LOOK_WINDOWS)) {
        return false;
    }
    if (fm_demod_pilot_db(&w->demod) >= SCAN_NOTHING_DB && !look_wait(w, hz, SCAN_WINDOWS)) {
        return false;
    }
    l->pilot = fm_demod_pilot_db(&w->demod);
    l->off_hz = fm_demod_offset_hz(&w->demod);
    return true;
}

/* A station is heard on the steps beside it too, off its middle: of three in a
 * row the one nearest the middle is the station. */
static bool is_station(const look_t *a, int n, int i)
{
    if (a[i].pilot < SCAN_PILOT_DB || fabsf(a[i].off_hz) > SCAN_OFF_HZ) {
        return false;
    }
    for (int k = i - 1; k <= i + 1; k += 2) {
        if (k >= 0 && k < n && a[k].pilot >= SCAN_PILOT_DB && fabsf(a[k].off_hz) < fabsf(a[i].off_hz)) {
            return false;
        }
    }
    return true;
}

static void found_add(uint32_t hz, const look_t *l)
{
    xSemaphoreTake(s_mu, portMAX_DELAY);
    if (s_st.found < OS_FM_FOUND_MAX) {
        os_fm_station_t *f = &s_found[s_st.found++];
        memset(f, 0, sizeof *f);
        f->freq_hz = hz;
        f->pilot_db = (int16_t)lrintf(l->pilot);
        f->pty = -1;
    }
    xSemaphoreGive(s_mu);
}

/* Listens for its name: until it comes, or it is clear that none will. */
static bool name_one(work_t *w, int i)
{
    const uint32_t hz = s_found[i].freq_hz;
    xSemaphoreTake(s_mu, portMAX_DELAY);
    s_st.freq_hz = hz;
    xSemaphoreGive(s_mu);
    w->hz = 0; /* the last step may have been this one */
    board_iq_tune(hz);
    if (!look_wait(w, hz, 1)) {
        return false;
    }
    const uint32_t since = now_ms();
    while (!w->rds.name[0]) {
        const uint32_t ms = now_ms() - since;
        if (ms > SCAN_NAME_MS || (ms > SCAN_NO_RDS_MS && w->rds.blocks_ok < 4)) {
            break;
        }
        if (!wanted(DO_SCAN) || board_iq_state() == BOARD_IQ_FAILED) {
            return false;
        }
        if (!work_step(w)) {
            vTaskDelay(pdMS_TO_TICKS(2));
        }
    }
    xSemaphoreTake(s_mu, portMAX_DELAY);
    strlcpy(s_found[i].name, w->rds.name, sizeof s_found[i].name);
    s_found[i].pty = w->rds.pty;
    s_st.named++;
    xSemaphoreGive(s_mu);
    return true;
}

static bool scan_run(work_t *w)
{
    static EXT_RAM_BSS_ATTR look_t a[OS_FM_STEPS];
    for (int i = 0; i < OS_FM_STEPS; i++) {
        xSemaphoreTake(s_mu, portMAX_DELAY);
        s_st.freq_hz = step_hz(i);
        s_st.scan_step = (uint16_t)i;
        xSemaphoreGive(s_mu);
        if (!look(w, step_hz(i), &a[i])) {
            return false;
        }
        s_levels[i] = (int8_t)lrintf(a[i].pilot);
        /* The step before is settled now that both its neighbours are known. */
        if (i && is_station(a, i + 1, i - 1)) {
            found_add(step_hz(i - 1), &a[i - 1]);
        }
    }
    if (is_station(a, OS_FM_STEPS, OS_FM_STEPS - 1)) {
        found_add(OS_FM_MAX_HZ, &a[OS_FM_STEPS - 1]);
    }
    xSemaphoreTake(s_mu, portMAX_DELAY);
    s_st.scan_step = OS_FM_STEPS;
    const int n = s_st.found;
    xSemaphoreGive(s_mu);
    for (int i = 0; i < n; i++) {
        if (!name_one(w, i)) {
            return false;
        }
    }
    return true;
}

/* False when the radio failed; cut short by the app is not a failure. */
static bool scan(work_t *w)
{
    if (!radio_start(w, OS_FM_MIN_HZ)) {
        return false;
    }
    const bool whole = scan_run(w);
    const bool failed = !whole && wanted(DO_SCAN);
    board_iq_stop();
    xSemaphoreTake(s_mu, portMAX_DELAY);
    s_st.scan_done = whole;
    if (whole && wanted(DO_SCAN)) {
        s_st.state = OS_FM_OFF;
        atomic_store(&s_job, DO_NOTHING);
    }
    xSemaphoreGive(s_mu);
    return !failed;
}

/* ---------------------------------------------------------------- its life */

static void work_free(work_t *w)
{
    if (w) {
        heap_caps_free(w->iq);
        heap_caps_free(w->sound);
        heap_caps_free(w);
    }
}

/* The filters are read a million times a second: internal RAM if there is any
 * to spare. The rings are only streamed through. */
static work_t *work_new(void)
{
    /* SIMD: the demodulator's vector loads fault in LP RAM, which is internal
     * memory like any other to an allocation that does not say so. */
    work_t *w = heap_caps_aligned_calloc(16, 1, sizeof *w, MALLOC_CAP_INTERNAL | MALLOC_CAP_SIMD);
    if (!w) {
        w = heap_caps_aligned_calloc(16, 1, sizeof *w, MALLOC_CAP_SPIRAM | MALLOC_CAP_SIMD);
    }
    if (!w) {
        return NULL;
    }
    w->iq = heap_caps_malloc(IQ_RING, MALLOC_CAP_SPIRAM);
    w->sound = heap_caps_malloc(SOUND_RING * sizeof *w->sound, MALLOC_CAP_SPIRAM);
    if (!w->iq || !w->sound || !fm_demod_init(&w->demod)) {
        work_free(w);
        return NULL;
    }
    fm_rds_init(&w->rds);
    w->demod.audio = w->audio;
    w->demod.audio_cap = sizeof w->audio / sizeof w->audio[0];
    w->demod.rds = w->bits;
    w->demod.rds_cap = sizeof w->bits / sizeof w->bits[0];
    return w;
}

static void worker(void *arg)
{
    (void)arg;
    work_t *w = work_new();
    s_w = w;
    for (;;) {
        /* Leaving and being asked again cannot cross: both hold the lock. */
        xSemaphoreTake(s_mu, portMAX_DELAY);
        const job_t job = atomic_load(&s_job);
        if (job == DO_NOTHING) {
            s_w = NULL;
            s_worker = NULL;
            xSemaphoreGive(s_mu);
            break;
        }
        xSemaphoreGive(s_mu);
        const bool ok = w && (job == DO_PLAY ? play(w) : scan(w));
        if (!ok) {
            ESP_LOGW(TAG, "%s", w ? "the radio did not start" : "no memory");
            xSemaphoreTake(s_mu, portMAX_DELAY);
            if (atomic_load(&s_job) == job) {
                atomic_store(&s_job, DO_NOTHING);
                s_st.state = OS_FM_FAILED;
            }
            xSemaphoreGive(s_mu);
        }
    }
    work_free(w);
    vTaskDeleteWithCaps(NULL);
}

static void forget_station(uint32_t hz)
{
    s_st.freq_hz = hz;
    s_st.signal = OS_FM_SIGNAL_NONE;
    s_st.pilot_db = -127;
    s_st.pty = -1;
    s_st.name[0] = '\0';
    s_st.text[0] = '\0';
}

/* Lock held. */
static bool begin(job_t job, os_fm_state_t state)
{
    atomic_store(&s_job, job);
    s_st.state = state;
    if (s_worker) {
        return true;
    }
    if (!task_new(worker, "fm_work", 6144, NULL, WORK_PRIO, &s_worker)) {
        s_worker = NULL;
        atomic_store(&s_job, DO_NOTHING);
        s_st.state = OS_FM_FAILED;
        return false;
    }
    return true;
}

static bool ready(void)
{
    if (!board_fm_available()) {
        return false;
    }
    if (!s_mu) {
        s_mu = xSemaphoreCreateMutex();
        memset(s_levels, -127, sizeof s_levels);
        forget_station(0);
    }
    return s_mu != NULL;
}

bool os_fm_play(uint32_t freq_hz)
{
    if (freq_hz < OS_FM_MIN_HZ || freq_hz > OS_FM_MAX_HZ || !ready()) {
        return false;
    }
    const uint32_t steps = (freq_hz - OS_FM_MIN_HZ + OS_FM_STEP_HZ / 2) / OS_FM_STEP_HZ;
    const uint32_t hz = OS_FM_MIN_HZ + steps * OS_FM_STEP_HZ;
    xSemaphoreTake(s_mu, portMAX_DELAY);
    const bool on = atomic_load(&s_job) == DO_PLAY;
    bool ok = true;
    if (!on || hz != s_st.freq_hz) {
        forget_station(hz);
        atomic_store(&s_want_hz, hz);
        ok = begin(DO_PLAY, OS_FM_STARTING);
    }
    xSemaphoreGive(s_mu);
    if (!on && ok) {
        os_nowplaying_stop(); /* Music, playing or paused: there is one speaker */
    }
    return ok;
}

bool os_fm_scan(void)
{
    if (!ready()) {
        return false;
    }
    xSemaphoreTake(s_mu, portMAX_DELAY);
    bool ok = true;
    if (atomic_load(&s_job) != DO_SCAN) {
        forget_station(OS_FM_MIN_HZ);
        s_st.scan_step = 0;
        s_st.found = 0;
        s_st.named = 0;
        s_st.scan_done = false;
        memset(s_levels, -127, sizeof s_levels);
        ok = begin(DO_SCAN, OS_FM_SCANNING);
    }
    xSemaphoreGive(s_mu);
    return ok;
}

void os_fm_stop(void)
{
    if (!s_mu) {
        return;
    }
    xSemaphoreTake(s_mu, portMAX_DELAY);
    atomic_store(&s_job, DO_NOTHING);
    s_st.state = OS_FM_OFF;
    s_st.signal = OS_FM_SIGNAL_NONE;
    s_st.pilot_db = -127;
    xSemaphoreGive(s_mu);
}

/* ----------------------------------------------------------------- answers */

/* As much as the app's header knew of: a later API may add at the end. */
static bool give(void *out, uint32_t size, void *mine, uint32_t whole)
{
    if (!size || size > whole) {
        return false;
    }
    *(uint32_t *)mine = size;
    memcpy(out, mine, size);
    return true;
}

static os_fm_antenna_t antenna(void)
{
    if (board_info()->target != BOARD_TARGET_T_DISPLAY_P4) {
        return OS_FM_ANT_FIXED; /* V2 and the AIR have no selector */
    }
    return board_lora_antenna() == BOARD_ANT_EXTERNAL ? OS_FM_ANT_EXTERNAL : OS_FM_ANT_INTERNAL;
}

bool os_fm_status(os_fm_status_t *out)
{
    if (!out) {
        return false;
    }
    os_fm_status_t st = {.pty = -1, .pilot_db = -127};
    if (s_mu) {
        xSemaphoreTake(s_mu, portMAX_DELAY);
        st = s_st;
        xSemaphoreGive(s_mu);
    }
    st.sound = atomic_load(&s_has_sound);
    st.antenna = antenna();
    return give(out, out->size, &st, sizeof st);
}

bool os_fm_found(int i, os_fm_station_t *out)
{
    if (!out || !s_mu) {
        return false;
    }
    xSemaphoreTake(s_mu, portMAX_DELAY);
    const bool ok = i >= 0 && i < s_st.found;
    os_fm_station_t f = {0};
    if (ok) {
        f = s_found[i];
    }
    xSemaphoreGive(s_mu);
    return ok && give(out, out->size, &f, sizeof f);
}

int os_fm_levels(int8_t *db, int max)
{
    const int n = max < OS_FM_STEPS ? max : OS_FM_STEPS;
    if (!db || n <= 0) {
        return 0;
    }
    if (s_mu) {
        memcpy(db, s_levels, (size_t)n);
    } else {
        memset(db, -127, (size_t)n);
    }
    return n;
}
