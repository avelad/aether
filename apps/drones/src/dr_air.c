/*
 * The receiver's task (dr_air.h). It runs on core 0, under the screen: while
 * the system's radio task waits for a burst it keeps core 1 to itself, and
 * looking into one takes 15 ms on core 0 and ten times that on core 1.
 */
#include "dr_air.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "dr_dsp.h"
#include "dr_link.h"
#include "dr_rx.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "os_rf.h"

#define GAIN      70 /* a fixed one: a drone at 400 m and one on the table were both read */
#define GAIN_C5   65 /* as loud as the C6's 70 there, by the noise of an empty channel */
#define RATE_C5   20000000 /* V2's and the AIR's co-processor has no 16 MS/s */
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

/* Going round the band: every link is 9 or 18 MHz wide and is told by the
 * middle 3.5 of a burst, so no channel falls between two of these. */
#define CENTRES   9
#define CENTRE(i) (2408000u + 8000u * (uint32_t)(i))
#define DWELL     6        /* bursts on each: the link's telling symbols are in some */
#define CHECK     10000000 /* us between two looks at a link that was heard */
#define KNOWN     8        /* bursts that tell how loud nothing is on a centre */

static SemaphoreHandle_t s_lock, s_done;
static dr_state_t s_st;
static volatile uint32_t s_gen;
static volatile bool s_stop, s_wanted;
static bool s_running;

static struct {
    os_rf_session_t *s;
    uint32_t khz;    /* where it listens */
    uint32_t rate;   /* samples a second: DR_RATE, or RATE_C5 made into it */
    int len;         /* samples of a burst at DR_RATE */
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

static struct {
    bool on;       /* going round, or on DroneID's channel */
    int centre;
    int taken;     /* bursts on it */
    int left;      /* centres to go */
    int64_t due;   /* us, the next round */
    float quiet[CENTRES];
    uint8_t seen[CENTRES];
} s_near;

static int16_t s_iq[2 * DR_BURST];
static int16_t *s_raw; /* a burst as taken, while the rate is not DR_RATE */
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

/* The rate to ask a radio for: DR_RATE, else the C5's, else none (0). */
static uint32_t rate_of(const os_rf_info_t *f)
{
    uint32_t rate = 0;
    for (int i = 0; i < f->iq_rate_count; i++) {
        if (f->iq_rate_hz[i] == DR_RATE || (f->iq_rate_hz[i] == RATE_C5 && !rate)) {
            rate = f->iq_rate_hz[i];
        }
    }
    return rate;
}

static bool open_radio(void)
{
    int index = -1;
    for (int i = 0; i < os_rf_count(); i++) {
        os_rf_info_t f = {.size = sizeof f};
        if (os_rf_info(i, &f) && f.modes & OS_RF_IQ && f.iq_samples_max >= DR_BURST && rate_of(&f)) {
            index = i;
            s_air.rate = rate_of(&f);
        }
    }
    if (index < 0) {
        ended(DR_NO_RADIO);
        return false;
    }
    s_air.len = s_air.rate == DR_RATE ? DR_BURST : DR_BURST * 4 / 5;
    if (s_air.rate != DR_RATE && !s_raw) {
        s_raw = malloc(sizeof s_iq);
    }
    if (s_air.rate != DR_RATE && !s_raw) {
        ended(DR_NO_MEMORY);
        return false;
    }
    /* No period: a burst as soon as the last was read out, so they fall
     * anywhere in the drones' 0.64 s, and no request is late for one. */
    const os_rf_cfg_t c = {.size = sizeof c,
        .mode = OS_RF_IQ,
        .freq_hz = s_air.khz * 1000u,
        .iq_rate_hz = s_air.rate,
        .iq_samples = DR_BURST,
        .ring_bytes = SLOTS * DR_BURST * 4,
        .iq_gain = s_air.rate == DR_RATE ? GAIN : GAIN_C5};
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
    const int64_t lead = (s_air.len - DR_FRAME) / 2;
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

static void look(int64_t at)
{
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
        dr_heard(&s_st.track, at + f.at - DR_REF_AT, s_air.khz, snr, &m);
    }
    dr_forget(&s_st.track, s_air.ticks);
    release();
    aim();
}

/* ------------------------------------------------------------ video links */

static void tune(uint32_t khz)
{
    if (khz != s_air.khz) {
        s_air.khz = khz;
        s_air.aim = 0;
        if (s_air.s) {
            os_rf_tune(s_air.s, khz * 1000u);
        }
    }
}
static void go_round(int centre)
{
    s_near.on = true;
    s_near.centre = centre;
    s_near.taken = 0;
    s_near.left = CENTRES;
    tune(CENTRE(centre));
}
/* Back to DroneID, until the next round. */
static void settle(int64_t now)
{
    s_near.on = false;
    s_near.due = now + (s_st.link.id ? CHECK : s_st.cfg.again_s * 1000000LL);
    tune(s_st.cfg.khz);
}

/* How loud nothing is on a centre: the quietest burst, forgotten slowly. */
static float quiet(int c, float level)
{
    float *q = &s_near.quiet[c];
    *q = !s_near.seen[c] || level < *q * 1.02f ? level : *q * 1.02f;
    s_near.seen[c] += s_near.seen[c] < KNOWN;
    float least = *q;
    for (int i = 0; i < CENTRES && s_near.seen[c] < KNOWN; i++) {
        least = s_near.seen[i] && s_near.quiet[i] < least ? s_near.quiet[i] : least;
    }
    return least;
}
/* True when there is a link in the burst. */
static bool look_near(int64_t at)
{
    const int c = s_near.centre;
    dr_link_t l;
    const int64_t t0 = esp_timer_get_time();
    dr_link_find(s_iq, s_near.seen[c] < KNOWN ? 0 : s_near.quiet[c], &l);
    const bool is = dr_is_link(&l);
    const float noise = quiet(c, l.level);
    hold();
    s_st.bursts++;
    s_st.find_us = (uint32_t)(esp_timer_get_time() - t0);
    s_st.ticks = s_air.ref;
    s_st.ticks_us = s_air.ref_us;
    if (is) {
        dr_link_heard(&s_st.link, DR_LINK_ID, at, CENTRE(c), 20 * log10f(l.peak / (noise + 1e-3f)));
    }
    dr_forget(&s_st.track, s_air.ticks);
    release();
    if (++s_near.taken >= DWELL && !is) {
        s_near.taken = 0;
        s_near.left--;
        s_near.centre = (c + 1) % CENTRES;
    }
    return is;
}

/* A new listening: round the band first, if links are looked for. */
static void set_out(void)
{
    memset(&s_near, 0, sizeof s_near);
    hold();
    if (s_st.first) {
        go_round(0);
    } else {
        tune(s_st.cfg.khz);
    }
    s_st.round = s_near.on;
    release();
}
/* What to listen for next. A drone heard on DroneID's channel comes first:
 * its next frame would go by unheard, and it says more than any link. */
static void plan(bool heard)
{
    const int64_t now = esp_timer_get_time();
    bool waited_for = false;
    bool named = false;
    hold();
    for (int i = 0; i < DR_DRONES; i++) {
        const dr_drone_t *d = &s_st.track.drone[i];
        const bool here = d->id && s_air.ticks - d->last < DR_LOST_S * DR_TICKS;
        waited_for |= here && d->timed;
        named |= here && d->shown;
    }
    const dr_cfg_t *cfg = &s_st.cfg;
    dr_drone_t *l = &s_st.link;
    if (l->id && (named || !cfg->links || s_air.ticks - l->last > DR_LINK_LOST_S * DR_TICKS)) {
        *l = (dr_drone_t){0};
    }
    const bool was_first = s_st.first;
    if (was_first && !s_st.until_us) {
        s_st.until_us = now + cfg->first_s * 1000000LL;
    }
    s_st.first = was_first && cfg->links && !heard && now < s_st.until_us;
    if (s_near.on) {
        const bool done = was_first ? !s_st.first : s_near.left <= 0;
        if (heard || done || !cfg->links) {
            settle(now);
        } else {
            tune(CENTRE(s_near.centre));
        }
    } else if (s_st.first) {
        go_round(0);
    } else if (cfg->links && !waited_for && (l->id || cfg->again_s) && now >= s_near.due) {
        go_round(l->id ? (int)((l->khz - CENTRE(0)) / 8000) : 0);
    } else {
        tune(cfg->khz);
    }
    s_st.round = s_near.on;
    release();
}

static void take(const os_rf_rec_t *r)
{
    const int64_t at = clock_in(r);
    bool link = false;
    s_air.heard_us = r->t_us;
    s_air.fails = 0;
    if (r->freq_hz == s_air.khz * 1000u) { /* or it was taken before the last tuning */
        if (s_near.on) {
            link = look_near(at);
        } else {
            look(at);
        }
    }
    plan(link);
}

static void listen(void)
{
    if (!s_air.khz) {
        set_out();
    }
    if (!s_air.s && !open_radio()) {
        return;
    }
    os_rf_rec_t r = {.size = sizeof r};
    const bool same = s_air.rate == DR_RATE;
    if (os_rf_read(s_air.s, &r, same ? s_iq : s_raw, sizeof s_iq, 100)) {
        if (r.type == OS_RF_REC_STOPPED) {
            again(r.status);
        } else if (r.type == OS_RF_REC_IQ && r.bytes >= sizeof s_iq) {
            if (!same) {
                dr_from20(s_raw, DR_BURST, s_iq, DR_BURST);
            }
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
                ended(DR_OK);
            }
            s_air.khz = 0;
            vTaskDelay(pdMS_TO_TICKS(50));
        }
    }
    os_rf_close(s_air.s);
    s_air.s = NULL;
    xSemaphoreGive(s_done);
    vTaskDelete(NULL);
}

bool dr_air_start(const dr_cfg_t *cfg)
{
    memset(&s_st, 0, sizeof s_st);
    s_st.cfg = *cfg;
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
    free(s_raw);
    s_raw = NULL;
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
        s_st.first = s_st.cfg.links;
        s_st.until_us = 0;
    }
    release();
}
void dr_air_set(const dr_cfg_t *cfg)
{
    if (!s_running) {
        s_st.cfg = *cfg;
        return;
    }
    hold();
    if (s_st.until_us) {
        s_st.until_us += (cfg->first_s - s_st.cfg.first_s) * 1000000LL;
    }
    if (cfg->khz != s_st.cfg.khz) { /* a drone's turn on this one is not known */
        dr_restart(&s_st.track);
    }
    if (cfg->again_s != s_st.cfg.again_s) {
        s_near.due = 0;
    }
    s_st.cfg = *cfg;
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
