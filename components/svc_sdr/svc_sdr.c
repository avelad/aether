#include "svc_sdr.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "os_svc.h"
#include "os_update.h"
#include "rid_link.h"
#include "sdr_dsp.h"
#include "spec_acc.h"

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "coproc.h"
#include "svc_scan.h"
#endif

static const char *TAG = "svc_sdr";

typedef struct {
    uint8_t rate;      /* rid_link_sdr_rate_t */
    uint32_t hz;       /* ...its samples a second */
    uint8_t filter;    /* capacitor code, or RID_LINK_SDR_FILTER_CAL */
    uint32_t usable_hz;
} view_def_t;

/* The C6's (ESPECTRO §10.2), then the C5's (§10.6): the flat stretch of each,
 * with a margin inside it. */
static const view_def_t VIEWS[2][SVC_SDR_VIEW_COUNT] = {
    {
        [SVC_SDR_VIEW_40] = {RID_LINK_SDR_RATE_80M, 80000000u, 12, 18000000u},
        [SVC_SDR_VIEW_20] = {RID_LINK_SDR_RATE_40M, 40000000u, RID_LINK_SDR_FILTER_CAL, 10000000u},
        [SVC_SDR_VIEW_10] = {RID_LINK_SDR_RATE_16M, 16000000u, 60, 5000000u},
    },
    {
        [SVC_SDR_VIEW_40] = {RID_LINK_SDR_RATE_80M, 80000000u, 0, 18000000u},
        [SVC_SDR_VIEW_20] = {RID_LINK_SDR_RATE_40M, 40000000u, RID_LINK_SDR_FILTER_CAL, 10000000u},
        [SVC_SDR_VIEW_10] = {RID_LINK_SDR_RATE_20M, 20000000u, 60, 5000000u},
    },
};

static const svc_sdr_chip_t CHIPS[2] = {
    {.name = "ESP32-C6", .tag = "C6", .gain = 60, .gain_max = 79, .samples_quick = RID_LINK_SDR_SAMPLES_MAX,
        .band_count = 1, .band = {{RID_LINK_SDR_MIN_KHZ, 2700000u}}},
    {.name = "ESP32-C5", .tag = "C5", .c5 = true, .gain = 60, .gain_max = 82, .band_count = 2,
        .band = {{RID_LINK_SDR_C5_LO_MIN_KHZ, RID_LINK_SDR_C5_LO_MAX_KHZ},
            {RID_LINK_SDR_C5_HI_MIN_KHZ, RID_LINK_SDR_C5_HI_MAX_KHZ}}},
};

const svc_sdr_chip_t *svc_sdr_chip(void)
{
    const board_info_t *bi = board_info();
    return &CHIPS[bi != NULL && bi->target != BOARD_TARGET_T_DISPLAY_P4 ? 1 : 0];
}

static const view_def_t *views(void)
{
    return VIEWS[svc_sdr_chip()->c5 ? 1 : 0];
}

/* The converter's offset and the LO leaking through sit on the centre; the
 * bins within this much of it are left out of every step (sdr_dsp_steps). */
#define NOTCH_HZ 200000.0

#define MAX_HOPS 160 /* in the 10 MHz view, 1850-2700 MHz is 85 and 4720-6200 is 148 */

static SemaphoreHandle_t s_mutex;
static volatile svc_sdr_state_t s_state;
static volatile bool s_stop;
static volatile bool s_task;

EXT_RAM_BSS_ATTR static uint32_t s_khz[BOARD_SPECTRUM_STEPS_MAX];
static uint16_t s_n;
static view_def_t s_view;
static uint8_t s_gain;
static uint8_t s_row_sweeps;

static uint32_t s_hop[MAX_HOPS]; /* centres, kHz */
static uint16_t s_hops;

EXT_RAM_BSS_ATTR static spec_acc_t s_acc;
EXT_RAM_BSS_ATTR static int8_t s_rows[SPEC_ROWS * SPEC_STEPS_MAX];
EXT_RAM_BSS_ATTR static int16_t s_iq[2 * RID_LINK_SDR_SAMPLES_MAX];
EXT_RAM_BSS_ATTR static float s_psd[SDR_DSP_NFFT];
EXT_RAM_BSS_ATTR static float s_db[BOARD_SPECTRUM_STEPS_MAX];
static bool s_filled[BOARD_SPECTRUM_STEPS_MAX];
static uint16_t s_rate_x10, s_step_us;
static svc_sdr_info_t s_info;

/* --- the hops ---------------------------------------------------------------
 *
 * Bursts edge to edge across the steps: each one's usable stretch starts
 * where the last one's ended, the first centred one stretch above the lowest
 * step. A centre stays inside the receiver's band, `hi_khz` its top. */
static void plan_hops(uint32_t hi_khz)
{
    s_hops = 0;
    const uint32_t half = s_view.usable_hz / 1000u;
    uint32_t centre = s_khz[0] + half;
    for (;;) {
        s_hop[s_hops++] = centre < hi_khz ? centre : hi_khz;
        if (centre + half > s_khz[s_n - 1] || s_hops == MAX_HOPS) {
            break;
        }
        centre += 2u * half;
    }
}

/* The band the steps are all inside, or -1. */
static int band_of(const uint32_t *khz, uint16_t n)
{
    const svc_sdr_chip_t *c = svc_sdr_chip();
    for (int b = 0; b < c->band_count; b++) {
        if (khz[0] >= c->band[b].lo_khz && khz[n - 1] <= c->band[b].hi_khz) {
            return b;
        }
    }
    return -1;
}

/* --- one burst --------------------------------------------------------------- */

#ifdef ESP_PLATFORM

static bool capture(uint32_t centre_khz, rid_link_sdr_cap_t *cap)
{
    const rid_link_sdr_req_t req = {
        .centre_khz = centre_khz,
        .rate = s_view.rate,
        .filter = s_view.filter,
        .gain = s_gain,
        .n = RID_LINK_SDR_SAMPLES_MAX,
    };
    return coproc_sdr_capture(&req, cap, s_iq);
}

#else

/* THE SIMULATOR'S AIR. No radio, so a burst is made up: the floor the
 * chip shows with nothing on (a few counts of noise), Wi-Fi on channels 1, 6
 * and 11, and 42, 52 and 149, coming and going, a Bluetooth hop or two, and
 * channel 100, the first of 6 GHz Wi-Fi at 5955 MHz and the B1 downlink at
 * 2140 MHz as steady blocks -- the screen then
 * has what it has on a real board to draw. Delivered upside down, as both
 * chips deliver it, so the same arithmetic turns it round. */
static uint32_t s_rng = 0x1234567u;
static float frand(void)
{
    s_rng = s_rng * 1664525u + 1013904223u;
    return (float)((s_rng >> 8) + 0.5) / 16777216.0f;
}

static void add_block(int16_t *iq, unsigned n, double rel_hz, double width_hz, double amp, double rate)
{
    /* A band of carriers, random phases: wideband enough to read as one. */
    const int tones = 24;
    for (int t = 0; t < tones; t++) {
        const double f = rel_hz - width_hz / 2 + width_hz * (t + frand()) / tones;
        const double ph = 2 * M_PI * frand();
        const double w = 2 * M_PI * f / rate;
        for (unsigned s = 0; s < n; s++) {
            const double a = w * s + ph;
            iq[2 * s] = (int16_t)(iq[2 * s] + lround(amp * cos(a)));
            iq[2 * s + 1] = (int16_t)(iq[2 * s + 1] - lround(amp * sin(a)));
        }
    }
}

static void sim_air(uint32_t centre_khz, double rate, int16_t *iq, unsigned n)
{
    for (unsigned s = 0; s < n; s++) {
        const float u1 = frand(), u2 = frand(), u3 = frand(), u4 = frand();
        iq[2 * s] = (int16_t)lroundf(3.0f * sqrtf(-2.0f * logf(u1)) * cosf(6.2831853f * u2));
        iq[2 * s + 1] = (int16_t)lroundf(3.0f * sqrtf(-2.0f * logf(u3)) * cosf(6.2831853f * u4));
    }
    static const struct {
        double f, w, amp, duty;
    } air[] = {
        {2412e6, 18e6, 9, 0.5}, {2437e6, 18e6, 14, 0.8}, {2462e6, 18e6, 6, 0.3},
        {2140e6, 18e6, 7, 1.0}, {2402e6, 1e6, 20, 0.15}, {2480e6, 1e6, 18, 0.15},
        {2655e6, 18e6, 4, 1.0},
        {5210e6, 76e6, 9, 0.7}, {5260e6, 18e6, 5, 0.3}, {5500e6, 18e6, 12, 1.0}, {5745e6, 18e6, 7, 0.4},
        {5955e6, 18e6, 8, 1.0},
    };
    for (size_t i = 0; i < sizeof air / sizeof air[0]; i++) {
        const double rel = air[i].f - centre_khz * 1e3;
        if (fabs(rel) - air[i].w / 2 < rate / 2 && frand() < air[i].duty) {
            add_block(iq, n, rel, air[i].w, air[i].amp, rate);
        }
    }
}

static bool capture(uint32_t centre_khz, rid_link_sdr_cap_t *cap)
{
    sim_air(centre_khz, s_view.hz, s_iq, RID_LINK_SDR_SAMPLES_MAX);
    vTaskDelay(pdMS_TO_TICKS(4)); /* what a burst and its reads cost on the link */
    *cap = (rid_link_sdr_cap_t){
        .lo_khz = centre_khz, .n = RID_LINK_SDR_SAMPLES_MAX, .rate = s_view.rate,
        .flags = RID_LINK_SDR_COMPLETE, .gain_min = 62, .gain_max = 64,
    };
    return true;
}

#endif

/* --- the link ---------------------------------------------------------------- */

/* Raw bursts (svc_sdr_iq_*): held by one os_rf session, never with the sweep. */
static volatile bool s_iq_held;
static uint8_t s_iq_features;

#ifdef ESP_PLATFORM
static bool s_borrowed;

/* The link, and the co-processor in the capture mode: SVC_SDR_RUNNING or why
 * not. The long mode is the first MODE_SET after a power cycle (rid_link.h). */
static svc_sdr_state_t enter_mode(bool long_mode)
{
    /* The Wi-Fi switch is off by now (svc_sdr_iq_claim, svc_sdr_start), but its
     * station takes up to about a second to leave, and the link it holds
     * until then is not one to borrow: it would go with the station. */
    for (int waited = 0; svc_scan_link_lent() && waited < 5000; waited += 20) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    s_borrowed = svc_scan_link_borrow(5000);
    if (!s_borrowed) {
        return SVC_SDR_FAILED;
    }
    if (long_mode && coproc_is_up()) {
        coproc_stop();
    }
    if (!coproc_is_up()) {
        if (!coproc_start()) {
            return SVC_SDR_FAILED;
        }
        /* POWERED JUST NOW, IT IS STILL BOOTING. The link is up before the
         * far chip listens on it (measured on V1: its clock read 470 ms half
         * a second after "link up"), and a mode asked for meanwhile is lost
         * at once. Its version is the first thing it answers. */
        char ver[48];
        bool talking = false;
        for (int i = 0; i < 12 && !talking; i++) {
            talking = coproc_version(ver, sizeof ver);
            if (!talking) {
                vTaskDelay(pdMS_TO_TICKS(250));
            }
        }
        if (!talking) {
            return SVC_SDR_FAILED;
        }
    }
    rid_link_status_t st;
    if (!coproc_set_mode(RID_LINK_MODE_SDR, long_mode ? RID_LINK_SDR_MODE_LONG : 0)) {
        /* A chip that cannot capture says so in its status; one that said
         * nothing is a link that failed. */
        return coproc_status(&st) && !(st.features & RID_LINK_FEAT_SDR) ? SVC_SDR_NO_CHIP : SVC_SDR_FAILED;
    }
    s_iq_features = coproc_status(&st) ? st.features : 0;
    return SVC_SDR_RUNNING;
}

static bool enter(void)
{
    /* A chip that keeps nothing for the capture has only the long mode. */
    const svc_sdr_state_t st = enter_mode(svc_sdr_chip()->samples_quick == 0);
    if (st != SVC_SDR_RUNNING) {
        s_state = st;
        return false;
    }
    return true;
}

static void leave(void)
{
    /* Never lent: whoever holds the link may be writing an update over it. */
    if (!s_borrowed) {
        return;
    }
    if (coproc_is_up()) {
        coproc_set_mode(RID_LINK_MODE_QUIET, 0);
    }
    s_borrowed = false;
    svc_scan_link_return();
    if (!svc_scan_running()) {
        coproc_stop();
    }
}
#else
static svc_sdr_state_t enter_mode(bool long_mode)
{
    (void)long_mode;
    s_iq_features = RID_LINK_FEAT_SDR | RID_LINK_FEAT_SDR_LONG;
    return SVC_SDR_RUNNING;
}
static bool enter(void)
{
    return true;
}
static void leave(void)
{
}
#endif

/* --- the task ---------------------------------------------------------------- */

/* A task made with its stack in PSRAM is deleted by the call that frees it. */
static void task_end(void)
{
#ifdef ESP_PLATFORM
    vTaskDeleteWithCaps(NULL);
#else
    vTaskDelete(NULL);
#endif
}

static void sweep_task(void *arg)
{
    (void)arg;
    os_update_before_coproc(&s_stop);
    if (s_stop) {
        s_state = SVC_SDR_OFF;
        s_task = false;
        task_end();
        return;
    }
    if (!enter()) {
        leave();
        s_task = false;
        task_end();
        return;
    }
    s_state = SVC_SDR_RUNNING;
    ESP_LOGI(TAG, "%u steps in %u bursts", (unsigned)s_n, (unsigned)s_hops);

    int64_t t0 = esp_timer_get_time();
    unsigned sweeps = 0;
    unsigned failures = 0;
    while (!s_stop) {
        for (uint16_t i = 0; i < s_n; i++) {
            s_db[i] = SPEC_NONE;
            s_filled[i] = false;
        }
        uint8_t gmin = 0xFF;
        uint8_t gmax = 0;
        uint16_t clipped = 0;
        for (uint16_t h = 0; h < s_hops && !s_stop; h++) {
            rid_link_sdr_cap_t cap;
            if (!capture(s_hop[h], &cap)) {
                if (++failures >= 5) {
                    ESP_LOGW(TAG, "the co-processor stopped answering");
                    s_state = SVC_SDR_FAILED;
                    s_stop = true;
                }
                continue;
            }
            failures = 0;
            gmin = cap.gain_min < gmin ? cap.gain_min : gmin;
            gmax = cap.gain_max > gmax ? cap.gain_max : gmax;
            clipped = (uint16_t)(clipped + cap.clipped);
            if (sdr_dsp_psd(s_iq, cap.n, true, s_psd)) {
                sdr_dsp_steps(s_psd, s_view.hz, s_hop[h] * 1e3, s_view.usable_hz,
                    NOTCH_HZ, s_khz, s_n, s_db, s_filled);
            }
        }
        if (s_stop) {
            break;
        }
        if (xSemaphoreTake(s_mutex, portMAX_DELAY) == pdTRUE) {
            spec_acc_push(&s_acc, s_db);
            s_info = (svc_sdr_info_t){gmin, gmax, clipped, s_hops};
            xSemaphoreGive(s_mutex);
        }
        sweeps++;
        const int64_t now = esp_timer_get_time();
        /* The first sweep reports at once: a whole-range sweep in the
         * narrowest view takes longer than the screen should wait. */
        if (now - t0 >= 1000000 || sweeps >= 8 || s_rate_x10 == 0) {
            s_rate_x10 = (uint16_t)((int64_t)sweeps * 10000000 / (now - t0));
            s_step_us = (uint16_t)((now - t0) / sweeps / (s_n ? s_n : 1));
            t0 = now;
            sweeps = 0;
        }
        /* The LVGL task and the rest of core 0's work get their turn. */
        vTaskDelay(1);
    }
    leave();
    if (s_state == SVC_SDR_RUNNING) {
        s_state = SVC_SDR_OFF;
    }
    s_task = false;
    ESP_LOGI(TAG, "stopped");
    task_end();
}

/* --- the API ------------------------------------------------------------------- */

bool svc_sdr_supported(void)
{
    return board_info() != NULL;
}

static bool task_create(void)
{
#ifdef ESP_PLATFORM
    return xTaskCreatePinnedToCoreWithCaps(sweep_task, "svc_sdr", 6144, NULL, 3, NULL, 1, MALLOC_CAP_SPIRAM) == pdPASS;
#else
    return xTaskCreatePinnedToCore(sweep_task, "svc_sdr", 6144, NULL, 3, NULL, 1) == pdPASS;
#endif
}

bool svc_sdr_start(const uint32_t *khz, uint16_t n, svc_sdr_view_t view, uint8_t gain, uint8_t row_sweeps)
{
    if (khz == NULL || n == 0 || n > BOARD_SPECTRUM_STEPS_MAX || view >= SVC_SDR_VIEW_COUNT ||
        !svc_sdr_supported()) {
        return false;
    }
    const int band = band_of(khz, n);
    if (band < 0) {
        return false;
    }
    svc_sdr_stop();
    if (s_iq_held) {
        /* An app's raw bursts have the co-processor (os_rf.h). */
        s_state = SVC_SDR_FAILED;
        return false;
    }
#ifdef ESP_PLATFORM
    if (os_radio_on(OS_RADIO_WIFI)) {
        s_state = SVC_SDR_NO_WIFI;
        return false;
    }
#endif
    if (s_mutex == NULL) {
        s_mutex = xSemaphoreCreateMutex();
        if (s_mutex == NULL) {
            return false;
        }
    }
    memcpy(s_khz, khz, sizeof(uint32_t) * n);
    s_n = n;
    s_view = views()[view];
    s_gain = gain;
    s_row_sweeps = row_sweeps ? row_sweeps : 1;
    plan_hops(svc_sdr_chip()->band[band].hi_khz);
    spec_acc_init(&s_acc, n, s_row_sweeps, s_rows);
    s_rate_x10 = 0;
    s_step_us = 0;
    s_info = (svc_sdr_info_t){0};
    s_stop = false;
    s_state = SVC_SDR_STARTING;
    s_task = true;
    /* Below the LVGL task: a burst and its reads keep the link ~25 ms. THE
     * STACK IS IN PSRAM. Internal DMA-capable memory is what the link's own
     * frame buffers come from, and on V1 with the keyboard a 6 KB internal
     * stack left too little for them: the first request after a cold start
     * found no frame and the chip never heard a thing (measured). Nothing
     * here touches flash, which is what a PSRAM stack may not do. */
    if (!task_create()) {
        s_task = false;
        s_state = SVC_SDR_FAILED;
        return false;
    }
    return true;
}

void svc_sdr_stop(void)
{
    if (!s_task) {
        return;
    }
    s_stop = true;
    /* The task hands the link back before it goes; a restart must not find
     * it still borrowed. A burst and its reads are well inside this. */
    for (int i = 0; i < 300 && s_task; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (s_task) {
        ESP_LOGW(TAG, "the sweep task did not stop in time");
    }
}

svc_sdr_state_t svc_sdr_state(void)
{
    return s_state;
}

bool svc_sdr_running(void)
{
    return s_task;
}

bool svc_sdr_read(board_spectrum_snapshot_t *out, uint16_t win_rows)
{
    if (out == NULL) {
        return false;
    }
    out->running = s_state == SVC_SDR_RUNNING;
    out->rate_x10 = s_rate_x10;
    out->step_us = s_step_us;
    if (!out->running || s_mutex == NULL || xSemaphoreTake(s_mutex, pdMS_TO_TICKS(20)) != pdTRUE) {
        out->n = 0;
        return false;
    }
    out->n = s_acc.n;
    out->sweeps = s_acc.sweeps;
    out->peak = spec_acc_peak(&s_acc, win_rows);
    for (uint16_t i = 0; i < s_acc.n; i++) {
        out->last[i] = s_acc.last[i];
        out->max[i] = spec_acc_max(&s_acc, i, win_rows);
        const float f = s_acc.floor_[i];
        out->floor[i] = f <= SPEC_NONE ? SPEC_NONE : (int8_t)(f - 0.5f);
    }
    xSemaphoreGive(s_mutex);
    return true;
}

size_t svc_sdr_rows(int8_t *dst, size_t max_rows)
{
    if (dst == NULL || s_state != SVC_SDR_RUNNING || s_mutex == NULL ||
        xSemaphoreTake(s_mutex, pdMS_TO_TICKS(20)) != pdTRUE) {
        return 0;
    }
    const size_t k = spec_acc_rows(&s_acc, dst, max_rows);
    xSemaphoreGive(s_mutex);
    return k;
}

void svc_sdr_info(svc_sdr_info_t *out)
{
    if (out == NULL) {
        return;
    }
    if (s_mutex != NULL && xSemaphoreTake(s_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
        *out = s_info;
        xSemaphoreGive(s_mutex);
    } else {
        *out = (svc_sdr_info_t){0};
    }
}

bool svc_sdr_view_info(svc_sdr_view_t view, svc_sdr_view_info_t *out)
{
    if (out == NULL || (unsigned)view >= SVC_SDR_VIEW_COUNT) {
        return false;
    }
    const view_def_t *v = &views()[view];
    *out = (svc_sdr_view_info_t){.rate_hz = v->hz, .flat_hz = v->usable_hz, .rate = v->rate, .filter = v->filter};
    return true;
}

/* --- raw bursts ---------------------------------------------------------------- */

bool svc_sdr_iq_claim(void)
{
    if (!svc_sdr_supported() || s_task || s_iq_held) {
        return false;
    }
    if (os_radio_on(OS_RADIO_WIFI)) {
        return false;
    }
    s_iq_held = true;
    return true;
}

svc_sdr_state_t svc_sdr_iq_enter(bool long_bursts)
{
    if (!s_iq_held) {
        return SVC_SDR_FAILED;
    }
    s_iq_features = 0;
    return enter_mode(long_bursts);
}

uint8_t svc_sdr_iq_features(void)
{
    return s_iq_features;
}

#ifdef ESP_PLATFORM
bool svc_sdr_iq_burst(const rid_link_sdr_req_t *req, rid_link_sdr_cap_t *cap, int16_t *iq)
{
    return s_iq_held && coproc_sdr_capture(req, cap, iq);
}
#else
/* THE SIMULATOR'S CLOCK: the host's, at the co-processor's 16 MHz. A timed
 * burst waits for it, and one asked for a time gone is missed, as on the chip. */
static uint32_t sim_clock(void)
{
    return (uint32_t)(esp_timer_get_time() * (int64_t)(RID_LINK_SDR_CLOCK_HZ / 1000000u));
}

bool svc_sdr_iq_burst(const rid_link_sdr_req_t *req, rid_link_sdr_cap_t *cap, int16_t *iq)
{
    /* The views' rates: rid_link.c is not part of the simulator. */
    uint32_t rate = 0;
    for (int v = 0; v < SVC_SDR_VIEW_COUNT; v++) {
        rate = views()[v].rate == req->rate ? views()[v].hz : rate;
    }
    if (!s_iq_held || rate == 0 || req->n == 0 || req->n > RID_LINK_SDR_SAMPLES_LONG) {
        return false;
    }
    *cap = (rid_link_sdr_cap_t){.lo_khz = req->centre_khz, .rate = req->rate};
    if (req->flags & RID_LINK_SDR_AT) {
        const int32_t ahead = (int32_t)(req->at - sim_clock());
        if (ahead < 0 || ahead > (int32_t)RID_LINK_SDR_AT_AHEAD_MAX) {
            cap->flags = ahead < 0 ? RID_LINK_SDR_MISSED : RID_LINK_SDR_EARLY;
            cap->now = sim_clock();
            return true;
        }
        while ((int32_t)(req->at - sim_clock()) > 0) {
            vTaskDelay(1);
        }
    }
    /* A timed trigger lands on its time (1-2 us late on V1). */
    cap->t_trig = (req->flags & RID_LINK_SDR_AT) ? req->at : sim_clock();
    sim_air(req->centre_khz, rate, iq, req->n);
    vTaskDelay(pdMS_TO_TICKS(4)); /* what a burst and its reads cost on the link */
    cap->n = req->n;
    cap->flags = RID_LINK_SDR_COMPLETE;
    cap->gain_min = cap->gain_max = req->gain == RID_LINK_SDR_GAIN_AGC ? 62 : req->gain;
    cap->filter = req->filter;
    cap->now = sim_clock();
    return true;
}
#endif

void svc_sdr_iq_release(void)
{
    if (!s_iq_held) {
        return;
    }
    leave();
    s_iq_held = false;
}
