/*
 * The receiver's task (dc_air.h). It runs on core 0, under the screen: while
 * the system's radio task waits for a burst it keeps core 1 to itself.
 */
#include "dc_air.h"

#include <string.h>

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "os_rf.h"

#define RATE    16000000u
#define SLOTS   4
#define TRIES   4       /* sessions that end before a burst, one after another */
#define SILENCE 6000000 /* us without a burst: the session is stuck */
#define PER_US  (DC_TICKS / 1000000)
/* The co-processor may be handing over two bursts already: asked for later
 * than this, one in six comes too late. */
#define AHEAD   (DC_TICKS * 110 / 1000)
#define LEAD    5000 /* ticks of a burst before the frame it was asked for */
#define LOST    (DC_TICKS * 5 / 2) /* unheard this long, it may be too weak for this gain */
#define MISSES  8    /* bursts asked for a base that did not hold it: it moved */
#define FRAMES  16   /* read in one burst at most */

/* Each half of the carriers lies whole in one of these, and none is on the
 * centre, where the receiver hears itself. */
static const uint32_t CENTRE[] = {1886112, 1893024};

/* The receiver's gains and what each takes off a level, in dB. */
static const struct {
    uint8_t index;
    float db;
} GAIN[] = {{70, 0}, {50, -17}, {30, -34}};
#define GAINS (int)(sizeof GAIN / sizeof GAIN[0])
#define LOUD  (-6.0f)  /* nearer to full scale than this, less gain */
#define FAINT (-32.0f) /* and further than this, more */
/* What dc_percent() calls nothing and everything. */
#define WEAKEST   (-35.0f)
#define STRONGEST 35.0f

static SemaphoreHandle_t s_lock, s_done;
static dc_state_t s_st;
static volatile bool s_stop, s_wanted;
static bool s_running;

static struct {
    os_rf_session_t *s;
    int fails;
    bool first;      /* no burst yet in this session */
    int half;        /* of CENTRE, where it is tuned */
    int gain;        /* of GAIN, this session's */
    int64_t begun;   /* and its first burst */
    uint32_t tick;   /* the last burst's, as the co-processor counts */
    int64_t ticks;   /* and as we do */
    int64_t ref;     /* our reckoning of its clock: ticks at a time */
    int64_t ref_us;
    int64_t heard_us;
    int64_t aim;     /* the burst asked for starts then; 0: none */
    int misses;
} s_air;
static uint64_t s_follow; /* under the lock */

static dc_rx_t s_rx;
static int16_t s_iq[2 * DC_BURST];

static void hold(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
}
static void release(void)
{
    xSemaphoreGive(s_lock);
}
static void ended(dc_err_t e)
{
    os_rf_close(s_air.s);
    s_air.s = NULL;
    hold();
    if (e != DC_OK) {
        s_st.err = e;
        s_wanted = false;
    }
    s_st.listening = s_wanted;
    release();
}
static dc_err_t reason(int e)
{
    switch (e) {
    case OS_RF_E_BUSY:
        return os_rf_wifi_on() ? DC_WIFI_ON : DC_RADIO_FAILED;
    case OS_RF_E_NO_MEMORY:
        return DC_NO_MEMORY;
    default:
        return DC_RADIO_FAILED;
    }
}

static bool open_radio(void)
{
    int index = -1;
    for (int i = 0; i < os_rf_count(); i++) {
        os_rf_info_t f = {.size = sizeof f};
        if (os_rf_info(i, &f) && f.modes & OS_RF_IQ && f.iq_samples_max >= DC_BURST) {
            index = i;
        }
    }
    if (index < 0) {
        ended(DC_NO_RADIO);
        return false;
    }
    /* No period: a burst as soon as the last was read out, so they fall
     * anywhere in the bases' 10 ms. */
    const os_rf_cfg_t c = {.size = sizeof c,
        .mode = OS_RF_IQ,
        .freq_hz = CENTRE[s_air.half] * 1000u,
        .iq_rate_hz = RATE,
        .iq_samples = DC_BURST,
        .ring_bytes = SLOTS * DC_BURST * 4,
        .iq_gain = GAIN[s_air.gain].index};
    const os_rf_err_t e = os_rf_open(index, &c, &s_air.s);
    if (e != OS_RF_OK) {
        s_air.s = NULL;
        ended(reason(e));
        return false;
    }
    s_air.first = true;
    s_air.heard_us = esp_timer_get_time() + SILENCE; /* starting takes a couple of seconds */
    s_air.aim = 0;
    s_air.misses = 0;
    s_rx = (dc_rx_t){0};
    return true;
}
static void close_radio(void)
{
    os_rf_close(s_air.s);
    s_air.s = NULL;
}
/* The session gave out: another, unless none has worked for a while. */
static void again(int why)
{
    if (why == OS_RF_E_BUSY || ++s_air.fails >= TRIES) {
        ended(reason(why));
        s_air.fails = 0;
        return;
    }
    close_radio();
}

/* The burst's trigger on a clock that does not wrap. Its arrival tells what
 * that clock reads now, late by the way over the link: some 40 ms, and now
 * and then 100 more, which must not move the reckoning at once. */
static int64_t clock_in(const os_rf_rec_t *r)
{
    if (s_air.first) {
        s_air.first = false;
        s_air.ticks = s_air.ref = s_air.begun = r->t_us * PER_US;
        s_air.ref_us = r->t_us;
        hold();
        dc_restart(&s_st.track);
        release();
    } else {
        s_air.ticks += r->iq_t - s_air.tick;
        const int64_t late = r->t_us - s_air.ref_us - (s_air.ticks - s_air.ref) / PER_US;
        s_air.ref_us = r->t_us - (late < 100 ? 0 : late - 100);
        s_air.ref = s_air.ticks;
    }
    s_air.tick = r->iq_t;
    return s_air.ticks;
}

static void tune(int half)
{
    if (half != s_air.half) {
        s_air.half = half;
        os_rf_tune(s_air.s, CENTRE[half] * 1000u);
    }
}

/* Waiting for one base: the next burst on its next frame. False when nobody
 * knows where that is. */
static bool aim(int64_t at)
{
    int carrier = 0;
    int64_t next = 0;
    const int64_t now = s_air.ref + (esp_timer_get_time() - s_air.ref_us) * PER_US;
    hold();
    dc_base_t *b = dc_find(&s_st.track, s_follow);
    if (b) {
        if (s_air.aim && at >= s_air.aim - 100) { /* this was the burst asked for */
            s_air.misses = b->last >= at ? 0 : s_air.misses + 1;
            s_air.aim = 0;
        }
        if (s_air.misses >= MISSES) {
            s_air.misses = 0;
            memset(b->bearer, 0, sizeof b->bearer);
        }
        const bool info = !(b->has_abilities && b->has_system);
        next = dc_next(b, now + AHEAD + LEAD, info, &carrier);
    }
    release();
    if (!next) {
        s_air.aim = 0;
        return false;
    }
    tune(carrier < DC_CARRIERS / 2 ? 1 : 0);
    if (!s_air.aim || s_air.aim < now) {
        s_air.aim = next - LEAD;
        os_rf_iq_at(s_air.s, s_air.tick + (uint32_t)(s_air.aim - s_air.ticks));
    }
    return true;
}
/* The gain that suits what is listened for: the most of all to find bases,
 * and for one that is followed, what leaves its level on the scale. */
static int gain_for(float loudest, int64_t silent)
{
    if (!s_follow || silent > LOST) {
        return 0;
    }
    if (loudest > LOUD && s_air.gain < GAINS - 1) {
        return s_air.gain + 1;
    }
    if (loudest > DC_QUIET && loudest < FAINT && s_air.gain > 0) {
        return s_air.gain - 1;
    }
    return s_air.gain;
}

static void take(const os_rf_rec_t *r)
{
    static dc_frame_t frame[FRAMES];
    float level[DC_CARRIERS];
    const int64_t at = clock_in(r);
    s_air.heard_us = r->t_us;
    s_air.fails = 0;
    const int64_t t0 = esp_timer_get_time();
    const int n = dc_receive(&s_rx, s_iq, r->freq_hz / 1000, RATE, frame, FRAMES, level);
    const uint32_t took = (uint32_t)(esp_timer_get_time() - t0);
    const float less = GAIN[s_air.gain].db;
    float followed = DC_QUIET;
    int64_t silent = 0;
    for (int c = 0; c < DC_CARRIERS; c++) {
        level[c] -= level[c] > DC_QUIET ? less : 0;
    }
    hold();
    for (int i = 0; i < n; i++) {
        dc_msg_t m;
        dc_parse(frame[i].a, &m);
        const int64_t when = at + (int64_t)(frame[i].at + .5f);
        dc_heard(&s_st.track, when, frame[i].carrier, frame[i].level - less, &m);
        const dc_base_t *b = dc_find(&s_st.track, s_follow);
        if (b && b->last == when) {
            followed = frame[i].level;
        }
    }
    const dc_base_t *who = dc_find(&s_st.track, s_follow);
    if (who) { /* the session that began after it was heard has its chance too */
        silent = at - (who->last > s_air.begun ? who->last : s_air.begun);
    }
    dc_levels(&s_st.track, at, level);
    s_st.bursts++;
    s_st.look_us = took;
    s_st.gain = GAIN[s_air.gain].index;
    s_st.ticks = s_air.ref;
    s_st.ticks_us = s_air.ref_us;
    release();
    const int gain = gain_for(followed, silent);
    if (gain != s_air.gain) {
        s_air.gain = gain;
        close_radio();
    } else if (!aim(at)) {
        tune(!s_air.half);
    }
}

static void listen(void)
{
    if (!s_air.s && !open_radio()) {
        return;
    }
    os_rf_rec_t r = {.size = sizeof r};
    if (os_rf_read(s_air.s, &r, s_iq, sizeof s_iq, 100)) {
        if (r.type == OS_RF_REC_STOPPED) {
            again(r.status);
        } else if (r.type == OS_RF_REC_IQ && r.bytes >= sizeof s_iq) {
            take(&r);
            /* With bursts waiting, reading never does: the idle task has to
             * run now and then, or the system's watchdog complains. */
            vTaskDelay(1);
        }
    } else if (esp_timer_get_time() - s_air.heard_us > SILENCE) {
        again(OS_RF_E_FAILED);
    }
}
static void task(void *arg)
{
    (void)arg;
    while (!s_stop) {
        if (s_wanted) {
            listen();
        } else {
            if (s_air.s) {
                ended(DC_OK);
            }
            vTaskDelay(pdMS_TO_TICKS(50));
        }
    }
    os_rf_close(s_air.s);
    s_air.s = NULL;
    xSemaphoreGive(s_done);
    vTaskDelete(NULL);
}

bool dc_air_start(void)
{
    memset(&s_st, 0, sizeof s_st);
    dc_track_init(&s_st.track);
    memset(&s_air, 0, sizeof s_air);
    s_stop = s_wanted = false;
    s_follow = 0;
    s_lock = xSemaphoreCreateMutex();
    s_done = xSemaphoreCreateBinary();
    s_running = s_lock && s_done && xTaskCreatePinnedToCore(task, "dect", 8192, NULL, 2, NULL, 0) == pdPASS;
    if (s_running) {
        dc_air_listen(true);
    } else {
        s_st.err = DC_NO_MEMORY;
    }
    return s_running;
}
void dc_air_stop(void)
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
    s_lock = s_done = NULL;
}
void dc_air_listen(bool on)
{
    if (!s_running) {
        return;
    }
    hold();
    s_wanted = on;
    s_st.listening = on;
    if (on) {
        s_st.err = DC_OK;
        s_st.bursts = 0;
    }
    release();
}
void dc_air_follow(uint64_t rfpi)
{
    if (!s_running) {
        return;
    }
    hold();
    s_follow = rfpi;
    release();
}
void dc_air_copy(dc_state_t *out)
{
    if (!s_lock) {
        *out = s_st;
        return;
    }
    hold();
    memcpy(out, &s_st, sizeof *out);
    release();
}
int64_t dc_ticks(const dc_state_t *s, int64_t us)
{
    return s->ticks_us ? s->ticks + (us - s->ticks_us) * PER_US : 0;
}
int dc_percent(float level)
{
    const float p = (level - WEAKEST) * 100 / (STRONGEST - WEAKEST);
    if (p < 1) {
        return 1;
    }
    return p > 100 ? 100 : (int)(p + .5f);
}
