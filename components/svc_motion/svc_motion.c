#include "svc_motion.h"

#include <string.h>

#include "board.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mag_fusion.h"
#include "nvs.h"
#include "os_power.h"

static const char *TAG = "motion";

#define PERIOD_MS 20            /* 50 Hz, LILYGO's rate */
#define STALE_US  1500000       /* a snapshot older than this is not current */

/* THE STORED CALIBRATION, STAMPED WITH THE FRAME IT WAS MEASURED IN.
 *
 * A calibration is an offset and a gain per axis, so it is only meaningful in
 * the axes it was taken in. Change what board_read_motion() returns and every
 * stored blob becomes actively wrong: the offset lands on the wrong axis and
 * leaves a residual bigger than the earth's field. Nothing on screen would say
 * so -- as far as the compass knows, it is calibrated. So the frame has a
 * number, it is written into the blob, and a blob that does not match is read
 * as absent. BUMP IT WHENEVER board_read_motion() CHANGES ITS MAGNETOMETER.
 *
 * 1  min/max fit, the AK09916's own axes.
 * 2  sphere fit, briefly an MPU-9250-style swap in board_read_mag().
 * 3  sphere fit, the AK09916's own axes.
 * 4  ellipsoid fit (offset + per-axis gain), every board's magnetometer
 *    aligned to its accelerometer by LILYGO's table (board.cpp). */
#define NVS_NS       "compass"
#define NVS_KEY      "cal"
#define MAGCAL_FRAME 4

static SemaphoreHandle_t s_lock;          /* guards s_state and s_params */
static motion_state_t s_state;
static magcal_params_t s_params;
static bool s_have;          /* s_params is a real calibration */

static TaskHandle_t s_task;
static volatile int s_users;         /* UI-task count of acquirers */
static volatile int s_cal_request;   /* 1 start, -1 cancel, 0 none */

/* The run's samples: 1.5 KB, and the task only ever needs one. */
EXT_RAM_BSS_ATTR static magcal_t s_run;

static void load(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    float buf[7];
    size_t len = sizeof buf;
    if (nvs_get_blob(h, NVS_KEY, buf, &len) == ESP_OK && len == sizeof buf && buf[0] == (float)MAGCAL_FRAME) {
        magcal_params_t p;
        memcpy(p.offset, buf + 1, sizeof p.offset);
        memcpy(p.scale, buf + 4, sizeof p.scale);
        if (magcal_params_valid(&p)) {
            s_params = p;
            s_have = true;
        }
    }
    nvs_close(h);
}

static bool save(const magcal_params_t *p)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    float buf[7];
    buf[0] = (float)MAGCAL_FRAME;
    memcpy(buf + 1, p->offset, sizeof p->offset);
    memcpy(buf + 4, p->scale, sizeof p->scale);
    bool ok = nvs_set_blob(h, NVS_KEY, buf, sizeof buf) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

void svc_motion_init(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
    load();
    s_state.calibrated = s_have;
    ESP_LOGI(TAG, "%s", s_have ? "calibration restored" : "no stored calibration");
}

bool svc_motion_calibrated(void)
{
    return s_have;
}

void svc_motion_get(motion_state_t *out)
{
    if (!out) {
        return;
    }
    if (!s_lock) {
        memset(out, 0, sizeof *out);
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_state;
    xSemaphoreGive(s_lock);
}

void svc_motion_cal_start(void)
{
    s_cal_request = 1;
}
void svc_motion_cal_cancel(void)
{
    s_cal_request = -1;
}

static void publish(const motion_state_t *st)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_state = *st;
    xSemaphoreGive(s_lock);
}

typedef struct {
    mag_fusion_t fusion;
    motion_state_t st;
    bool collecting;
    int64_t cal_started_ms;
    int64_t next_check_ms;
} motion_run_t;
/* Parked. Whatever a user sees next starts from a fresh level. */
static void motion_park(motion_run_t *r)
{
    if (r->collecting || r->st.attitude_valid) {
        r->collecting = false;
        mag_fusion_reset(&r->fusion);
        memset(&r->st, 0, sizeof r->st);
        r->st.calibrated = s_have;
        publish(&r->st);
    }
}
static void cal_request(motion_run_t *r, int64_t now_ms)
{
    const int req = s_cal_request;
    s_cal_request = 0;
    if (req == 1) {
        r->collecting = true;
        magcal_begin(&s_run);
        r->cal_started_ms = r->next_check_ms = now_ms;
        r->st.cal = MOTION_CAL_COLLECTING;
        r->st.cal_progress = 0;
        r->st.cal_checking = false;
        r->st.cal_why = MAGCAL_EVAL_NEED_MORE;
        r->st.cal_save_failed = false;
        ESP_LOGI(TAG, "calibration started");
    } else if (req == -1 && r->collecting) {
        r->collecting = false;
        r->st.cal = MOTION_CAL_IDLE;
        r->st.cal_checking = false;
    }
}
static void fuse(motion_run_t *r, const board_motion_t *m, int64_t now_ms)
{
    float cal[3];
    const float *field = NULL;
    if (m->mag_fresh) {
        if (r->collecting) {
            magcal_add(&s_run, m->mag_ut, now_ms);
        }
        /* Uncalibrated, the hard iron on these boards is bigger than the
         * earth's field: the fusion would level fine and point nowhere. No
         * field, then, and no bearing -- only attitude. */
        if (s_have) {
            magcal_apply(&s_params, m->mag_ut, cal);
            field = cal;
        }
    }
    if (mag_fusion_update(&r->fusion, m->t_us, m->accel_g, m->gyro_valid ? m->gyro_dps : NULL, field)) {
        mag_fusion_up(&r->fusion, r->st.up);
        mag_fusion_angles(&r->fusion, &r->st.pitch_deg, &r->st.roll_deg, NULL);
        r->st.attitude_valid = true;
        r->st.heading_deg = mag_fusion_heading(&r->fusion);
    }
}
static void cal_done(motion_run_t *r, const magcal_params_t *p, int64_t now_ms)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_params = *p;
    s_have = true;
    xSemaphoreGive(s_lock);
    r->st.cal_save_failed = !save(p);
    /* The yaw it had was set by the previous correction. */
    mag_fusion_reset(&r->fusion);
    r->collecting = false;
    r->st.cal = MOTION_CAL_DONE;
    r->st.cal_progress = 100;
    r->st.cal_checking = false;
    ESP_LOGI(TAG, "calibrated in %lld ms, %u samples, rms %.3f%s", (long long)(now_ms - r->cal_started_ms),
        s_run.count, (double)s_run.rms, r->st.cal_save_failed ? " (NOT SAVED)" : "");
}
static void cal_check(motion_run_t *r, int64_t now_ms)
{
    if (!r->collecting || now_ms < r->next_check_ms) {
        return;
    }
    r->next_check_ms = now_ms + MAGCAL_CHECK_MS;
    magcal_params_t p;
    const magcal_step_t step = magcal_check(&s_run, now_ms, &p);
    r->st.cal_progress = magcal_progress(&s_run);
    r->st.cal_checking = step == MAGCAL_STEP_CHECKING;
    r->st.cal_why = s_run.last;
    if (step == MAGCAL_STEP_DONE) {
        cal_done(r, &p, now_ms);
    } else if (now_ms - r->cal_started_ms >= MAGCAL_TIMEOUT_MS) {
        r->collecting = false;
        r->st.cal = MOTION_CAL_FAILED;
        r->st.cal_checking = false;
        ESP_LOGW(TAG, "calibration timed out (%u samples, last verdict %d)", s_run.count, (int)s_run.last);
    }
}
static void motion_step(motion_run_t *r)
{
    const int64_t now_us = esp_timer_get_time();
    const int64_t now_ms = now_us / 1000;
    cal_request(r, now_ms);
    board_motion_t m;
    r->st.imu = board_read_motion(&m);
    if (r->st.imu) {
        fuse(r, &m, now_ms);
    }
    /* Judged at the time of the read, not the top of the loop: the sample is
     * newer than `now_us`, and "the field arrived in the future" read as "no
     * field" -- a compass that showed its bearing one frame in a hundred. */
    const int64_t judged_us = r->st.imu ? m.t_us : esp_timer_get_time();
    if (judged_us - r->fusion.last_us > STALE_US) {
        r->st.attitude_valid = false;
    }
    r->st.heading_valid = s_have && mag_fusion_heading_ready(&r->fusion, judged_us);
    cal_check(r, now_ms);
    r->st.calibrated = s_have;
    publish(&r->st);
}
static void task(void *arg)
{
    (void)arg;
    static motion_run_t r;
    mag_fusion_reset(&r.fusion);
    for (;;) {
        if (s_users <= 0) {
            motion_park(&r);
            /* A request is left for the next user to find: a start that races
             * the unpark must not be lost, and release() leaves a cancel. */
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        motion_step(&r);
        vTaskDelay(pdMS_TO_TICKS(PERIOD_MS));
    }
}

void svc_motion_acquire(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
    os_power_imu_hold();
    s_users++;
    /* Created on first use and then kept: a parked task costs a wake every
     * 100 ms and nothing else, and it spares every user the teardown race
     * LILYGO's per-session task needs a semaphore for. ESP-IDF stacks are in
     * BYTES. */
    if (!s_task) {
        xTaskCreate(task, "motion", 4096, NULL, tskIDLE_PRIORITY + 2, &s_task);
    }
}

void svc_motion_release(void)
{
    if (s_users > 0) {
        s_users--;
    }
    /* The last one out abandons any run: a calibration nobody is watching
     * would store whatever the device was doing in a pocket. */
    if (s_users == 0) {
        s_cal_request = -1;
    }
    os_power_imu_release();
}
