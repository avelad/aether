#include "image_decode.h"
#include <stdlib.h>
#include <string.h>
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"

#define JOBS     32
#define PATH_CAP 768
typedef enum {
    EMPTY,
    QUEUED,
    WORKING,
    READY
} state_t;
typedef struct {
    state_t state;
    uint32_t id;
    char path[PATH_CAP];
    image_file_options_t options;
    image_decode_done_t done;
    void *user;
    image_bitmap_t bitmap;
} job_t;
EXT_RAM_BSS_ATTR static job_t s_jobs[JOBS];
static SemaphoreHandle_t s_lock, s_wake;
static lv_timer_t *s_poll;
static uint32_t s_id;
static bool s_running;

static void worker(void *arg)
{
    (void)arg;
    for (;;) {
        job_t job = {0};
        int slot = -1;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        /* FIFO across clients: new viewport tiles cannot starve an already
         * queued cover/preview. Cancelled slots carry no encoded allocations. */
        for (int i = 0; i < JOBS; i++) {
            if (s_jobs[i].state == QUEUED && (slot < 0 || (int32_t)(s_jobs[i].id - s_jobs[slot].id) < 0)) {
                slot = i;
            }
        }
        if (slot >= 0) {
            job = s_jobs[slot];
            s_jobs[slot].state = WORKING;
        }
        xSemaphoreGive(s_lock);
        if (slot < 0) {
            if (xSemaphoreTake(s_wake, pdMS_TO_TICKS(200)) == pdTRUE) {
                continue;
            }
            xSemaphoreTake(s_lock, portMAX_DELAY);
            bool queued = false;
            for (int i = 0; i < JOBS; i++) {
                if (s_jobs[i].state == QUEUED) {
                    queued = true;
                }
            }
            if (!queued) {
                s_running = false;
            }
            xSemaphoreGive(s_lock);
            if (!queued) {
                vTaskDelete(NULL);
                return;
            }
            continue;
        }
        image_bitmap_t bitmap = {0};
        image_decode_file(job.path, &job.options, &bitmap);
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (s_jobs[slot].id == job.id && s_jobs[slot].state == WORKING) {
            s_jobs[slot].bitmap = bitmap;
            memset(&bitmap, 0, sizeof bitmap);
            s_jobs[slot].state = READY;
        }
        xSemaphoreGive(s_lock);
        image_bitmap_free(&bitmap);
        vTaskDelay(1);
    }
}

static void poll(lv_timer_t *timer)
{
    for (int i = 0; i < JOBS; i++) {
        job_t job = {0};
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (s_jobs[i].state == READY) {
            job = s_jobs[i];
            memset(&s_jobs[i], 0, sizeof s_jobs[i]);
        }
        xSemaphoreGive(s_lock);
        if (job.id) {
            job.done(job.id, &job.bitmap, job.user);
            image_bitmap_free(&job.bitmap);
        }
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool pending = false;
    for (int i = 0; i < JOBS; i++) {
        if (s_jobs[i].state != EMPTY) {
            pending = true;
        }
    }
    xSemaphoreGive(s_lock);
    if (!pending) {
        lv_timer_pause(timer);
    }
}

uint32_t image_decode_submit(
    const char *path, const image_file_options_t *options, image_decode_done_t done, void *user)
{
    if (!path || strlen(path) >= PATH_CAP || !options || !done) {
        return 0;
    }
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
    if (!s_wake) {
        s_wake = xSemaphoreCreateBinary();
    }
    if (!s_lock || !s_wake) {
        return 0;
    }
    /* Completions are handed over within one display frame: a map tile the
     * card does not have is only downloaded once its failed read comes back.
     * The timer pauses itself whenever nothing is outstanding. */
    if (!s_poll) {
        s_poll = lv_timer_create(poll, 10, NULL);
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int slot = -1;
    for (int i = 0; i < JOBS; i++) {
        if (s_jobs[i].state == EMPTY) {
            slot = i;
            break;
        }
    }
    uint32_t id = 0;
    if (slot >= 0) {
        id = ++s_id;
        if (!id) {
            id = ++s_id;
        }
        s_jobs[slot] = (job_t){.state = QUEUED, .id = id, .options = *options, .done = done, .user = user};
        strcpy(s_jobs[slot].path, path);
        if (!s_running) {
            s_running = true;
            if (xTaskCreatePinnedToCore(worker, "image_decode", 12288, NULL, 2, NULL, 1) != pdPASS) {
                s_running = false;
                memset(&s_jobs[slot], 0, sizeof s_jobs[slot]);
                id = 0;
            }
        }
        if (id) {
            xSemaphoreGive(s_wake);
        }
    }
    xSemaphoreGive(s_lock);
    if (id) {
        lv_timer_resume(s_poll);
        lv_timer_ready(s_poll);
    }
    return id;
}

void image_decode_cancel(uint32_t request)
{
    if (!request || !s_lock) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < JOBS; i++) {
        if (s_jobs[i].id == request) {
            image_bitmap_free(&s_jobs[i].bitmap);
            memset(&s_jobs[i], 0, sizeof s_jobs[i]);
            break;
        }
    }
    xSemaphoreGive(s_lock);
}
