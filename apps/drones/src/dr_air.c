/*
 * The receiver's task (dr_air.h). It runs on core 0, under the screen: while
 * the system's radio task waits for a burst it keeps core 1 to itself, and
 * looking into one takes 15 ms on core 0 and ten times that on core 1.
 */
#include "dr_air.h"

#include <string.h>

#include "dr_rx.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "os_rf.h"

#define GAIN      70 /* a fixed one: a drone at 400 m and one on the table were both read */
#define SLOTS     4
#define TRIES     4 /* sessions that end before a burst, one after another */
#define SILENCE   6000000 /* us without a burst: the session is stuck */
#define PER_US    (DR_TICKS / 1000000)
/* The co-processor may be handing over two bursts already: asked for later
 * than this, one in six comes too late. */
#define AHEAD     (DR_TICKS * 110 / 1000)
/* Asked for sooner, the radio stands waiting when it could hear others; but
 * no later than the next chance to ask. */
#define SOON      (DR_TICKS * 60 / 1000)

static SemaphoreHandle_t s_lock, s_done;
static dr_state_t s_st;
static volatile uint32_t s_gen;
static volatile bool s_stop, s_wanted;
static bool s_running;

static struct {
    os_rf_session_t *s;
    int fails;
    bool first;      /* no burst yet in this session */
    uint32_t tick;   /* the last burst's, as the co-processor counts */
    int64_t ticks;   /* and as we do */
    int64_t ref;     /* our reckoning of its clock: ticks at a time */
    int64_t ref_us;
    int64_t heard_us;
    int64_t aim;     /* the burst asked for starts then */
    int64_t asked;   /* when that was last thought of */
} s_air;

static int16_t s_iq[2 * DR_BURST];
static float s_soft[DR_SOFT];

static void hold(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
}
static void release(void)
{
    xSemaphoreGive(s_lock);
    s_gen++;
}
static void ended(dr_err_t e)
{
    os_rf_close(s_air.s);
    s_air.s = NULL;
    hold();
    if (e != DR_OK) {
        s_st.err = e;
        s_wanted = false;
    }
    s_st.listening = s_wanted;
    release();
}
static dr_err_t reason(int e)
{
    switch (e) {
    case OS_RF_E_BUSY:
        return os_rf_wifi_on() ? DR_WIFI_ON : DR_RADIO_FAILED;
    case OS_RF_E_NO_MEMORY:
        return DR_NO_MEMORY;
    default:
        return DR_RADIO_FAILED;
    }
}

static bool open_radio(void)
{
    int index = -1;
    for (int i = 0; i < os_rf_count(); i++) {
        os_rf_info_t f = {.size = sizeof f};
        if (os_rf_info(i, &f) && f.modes & OS_RF_IQ && f.iq_samples_max >= DR_BURST) {
            index = i;
        }
    }
    if (index < 0) {
        ended(DR_NO_RADIO);
        return false;
    }
    /* No period: a burst as soon as the last was read out, so they fall
     * anywhere in the drones' 0.64 s, and no request is late for one. */
    const os_rf_cfg_t c = {.size = sizeof c,
        .mode = OS_RF_IQ,
        .freq_hz = DR_CHANNEL_KHZ * 1000u,
        .iq_rate_hz = DR_RATE,
        .iq_samples = DR_BURST,
        .ring_bytes = SLOTS * DR_BURST * 4,
        .iq_gain = GAIN};
    const os_rf_err_t e = os_rf_open(index, &c, &s_air.s);
    if (e != OS_RF_OK) {
        s_air.s = NULL;
        ended(reason(e));
        return false;
    }
    s_air.first = true;
    s_air.heard_us = esp_timer_get_time() + SILENCE; /* starting takes a couple of seconds */
    s_air.aim = 0;
    return true;
}
/* The session gave out: another, unless none has worked for a while. */
static void again(int why)
{
    if (why == OS_RF_E_BUSY || ++s_air.fails >= TRIES) {
        ended(reason(why));
        s_air.fails = 0;
        return;
    }
    os_rf_close(s_air.s);
    s_air.s = NULL;
}

/* The burst's trigger on a clock that does not wrap. Its arrival tells what
 * that clock reads now, late by the way over the link: some 40 ms, and now
 * and then 100 more, which must not move the reckoning at once. */
static int64_t clock_in(const os_rf_rec_t *r)
{
    if (s_air.first) {
        s_air.first = false;
        s_air.ticks = s_air.ref = r->t_us * PER_US;
        s_air.ref_us = r->t_us;
        hold();
        dr_restart(&s_st.track);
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

/* The next burst on a known drone's next frame, once it is near. */
static void aim(void)
{
    const int64_t now = s_air.ref + (esp_timer_get_time() - s_air.ref_us) * PER_US;
    int64_t soon = (now - s_air.asked) * 3 / 2;
    if (soon < SOON) {
        soon = SOON;
    } else if (soon > 5 * SOON) {
        soon = 5 * SOON;
    }
    s_air.asked = now;
    if (s_air.aim > now) {
        return; /* one is asked for */
    }
    const int64_t lead = (DR_BURST - DR_FRAME) / 2;
    dr_drone_t *who;
    hold();
    const int64_t at = dr_next(&s_st.track, now + AHEAD + lead, &who) - lead;
    const bool near = who && at < now + AHEAD + soon;
    if (near) {
        who->aimed = at;
    }
    release();
    if (near) {
        s_air.aim = at;
        os_rf_iq_at(s_air.s, s_air.tick + (uint32_t)(at - s_air.ticks));
    }
}

static void look(const os_rf_rec_t *r)
{
    const int64_t at = clock_in(r);
    s_air.heard_us = r->t_us;
    s_air.fails = 0;
    dr_found_t f;
    const int64_t t0 = esp_timer_get_time();
    dr_find(s_iq, &f);
    const int64_t t1 = esp_timer_get_time();
    float snr = 0;
    dr_msg_t m = {0};
    const bool frame = dr_is_frame(&f) && dr_demod(s_iq, &f, s_soft, &snr);
    if (frame) {
        uint8_t block[DR_BLOCK] = {0};
        const dr_code_t code = dr_decode(s_soft, block);
        dr_parse(code, block, &m);
    }
    hold();
    s_st.bursts++;
    s_st.find_us = (uint32_t)(t1 - t0);
    s_st.ticks = s_air.ref;
    s_st.ticks_us = s_air.ref_us;
    if (frame) {
        s_st.read_us = (uint32_t)(esp_timer_get_time() - t1);
        dr_heard(&s_st.track, at + f.at - DR_REF_AT, DR_CHANNEL_KHZ, snr, &m);
    }
    dr_forget(&s_st.track, s_air.ticks);
    release();
    aim();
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
            look(&r);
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
                ended(DR_OK);
            }
            vTaskDelay(pdMS_TO_TICKS(50));
        }
    }
    os_rf_close(s_air.s);
    s_air.s = NULL;
    xSemaphoreGive(s_done);
    vTaskDelete(NULL);
}

bool dr_air_start(void)
{
    memset(&s_st, 0, sizeof s_st);
    memset(&s_air, 0, sizeof s_air);
    s_stop = s_wanted = false;
    s_lock = xSemaphoreCreateMutex();
    s_done = xSemaphoreCreateBinary();
    s_running = s_lock && s_done && xTaskCreatePinnedToCore(task, "drones", 8192, NULL, 2, NULL, 0) == pdPASS;
    if (s_running) {
        dr_air_listen(true);
    } else {
        s_st.err = DR_NO_MEMORY;
    }
    s_gen++;
    return s_running;
}
void dr_air_stop(void)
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
void dr_air_listen(bool on)
{
    if (!s_running) {
        return;
    }
    hold();
    s_wanted = on;
    s_st.listening = on;
    if (on) {
        s_st.err = DR_OK;
        s_st.bursts = 0;
        s_st.since_us = esp_timer_get_time();
    }
    release();
}
uint32_t dr_air_gen(void)
{
    return s_gen;
}
void dr_air_copy(dr_state_t *out)
{
    if (!s_lock) {
        *out = s_st;
        return;
    }
    hold();
    memcpy(out, &s_st, sizeof *out);
    xSemaphoreGive(s_lock);
}
int64_t dr_ticks(const dr_state_t *s, int64_t us)
{
    return s->ticks + (us - s->ticks_us) * PER_US;
}
