/* The ESP-IDF surface this project actually uses, implemented for the host.
 * Measured, not guessed: 15 FreeRTOS identifiers, 12 NVS calls, 5 esp_timer,
 * one heap_caps. Anything not here was not being used. */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs_flash.h"

/* --- time ------------------------------------------------------------- */

int64_t esp_timer_get_time(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

struct esp_timer {
    void (*cb)(void *);
    void *arg;
    uint64_t period_us;
    pthread_t th;
    volatile bool run;
};

static void *timer_thread(void *p)
{
    struct esp_timer *t = p;
    while (t->run) {
        usleep((useconds_t)t->period_us);
        if (t->run && t->cb) {
            t->cb(t->arg);
        }
    }
    return NULL;
}

esp_err_t esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *out)
{
    if (!args || !out) {
        return ESP_ERR_INVALID_ARG;
    }
    struct esp_timer *t = calloc(1, sizeof *t);
    if (!t) {
        return ESP_ERR_NO_MEM;
    }
    t->cb = args->callback;
    t->arg = args->arg;
    *out = t;
    return ESP_OK;
}

esp_err_t esp_timer_start_periodic(esp_timer_handle_t t, uint64_t period_us)
{
    if (!t) {
        return ESP_ERR_INVALID_ARG;
    }
    t->period_us = period_us;
    t->run = true;
    pthread_create(&t->th, NULL, timer_thread, t);
    return ESP_OK;
}

esp_err_t esp_timer_stop(esp_timer_handle_t t)
{
    if (t) {
        t->run = false;
    }
    return ESP_OK;
}

esp_err_t esp_timer_delete(esp_timer_handle_t t)
{
    if (!t) {
        return ESP_OK;
    }
    t->run = false;
    free(t);
    return ESP_OK;
}

esp_reset_reason_t esp_reset_reason(void)
{
    const char *r = getenv("AETHER_SIM_RESET_REASON");
    return r && !strcmp(r, "panic") ? ESP_RST_PANIC : ESP_RST_POWERON;
}

void esp_restart(void)
{
    fprintf(stderr, "I sim: esp_restart() -- the app would reboot here\n");
    exit(0);
}

/* --- tasks ------------------------------------------------------------ */

typedef struct {
    TaskFunction_t fn;
    void *arg;
} launch_t;

static void *task_trampoline(void *p)
{
    launch_t l = *(launch_t *)p;
    free(p);
    l.fn(l.arg);
    return NULL;
}

int xTaskCreate(
    TaskFunction_t fn, const char *name, uint32_t stack, void *arg, uint32_t prio, TaskHandle_t *out)
{
    (void)name;
    (void)stack;
    (void)prio;
    launch_t *l = malloc(sizeof *l);
    if (!l) {
        return pdFAIL;
    }
    l->fn = fn;
    l->arg = arg;

    pthread_t th;
    if (pthread_create(&th, NULL, task_trampoline, l) != 0) {
        free(l);
        return pdFAIL;
    }
    pthread_detach(th);
    if (out) {
        *out = (TaskHandle_t)(uintptr_t)th;
    }
    return pdPASS;
}

int xTaskCreatePinnedToCore(TaskFunction_t fn, const char *name, uint32_t stack, void *arg, uint32_t prio,
    TaskHandle_t *out, int core)
{
    (void)core;   /* one core here; the pinning is the board's business */
    return xTaskCreate(fn, name, stack, arg, prio, out);
}

void vTaskDelay(TickType_t ticks)
{
    usleep((useconds_t)ticks * 1000);
}

void vTaskDelete(TaskHandle_t t)
{
    if (t == NULL) {
        pthread_exit(NULL);   /* the only form this codebase uses */
    }
}

/* --- semaphores ------------------------------------------------------- */

struct sim_sem {
    pthread_mutex_t m;
    pthread_cond_t c;
    bool is_mutex;
    int count;      /* counting semaphore only */
    int max;        /* ... and its ceiling; a binary one is max 1 */
};

static SemaphoreHandle_t make_mutex(bool recursive)
{
    struct sim_sem *s = calloc(1, sizeof *s);
    if (!s) {
        return NULL;
    }
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, recursive ? PTHREAD_MUTEX_RECURSIVE : PTHREAD_MUTEX_NORMAL);
    pthread_mutex_init(&s->m, &a);
    pthread_mutexattr_destroy(&a);
    s->is_mutex = true;
    return s;
}

SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    return make_mutex(false);
}
SemaphoreHandle_t xSemaphoreCreateRecursiveMutex(void)
{
    return make_mutex(true);
}

SemaphoreHandle_t xSemaphoreCreateBinary(void)
{
    struct sim_sem *s = calloc(1, sizeof *s);
    if (!s) {
        return NULL;
    }
    pthread_mutex_init(&s->m, NULL);
    pthread_cond_init(&s->c, NULL);
    s->is_mutex = false;
    s->count = 0;         /* binary semaphores start empty, as on FreeRTOS */
    s->max = 1;
    return s;
}

SemaphoreHandle_t xSemaphoreCreateCounting(uint32_t max, uint32_t initial)
{
    struct sim_sem *s = xSemaphoreCreateBinary();
    if (!s) {
        return NULL;
    }
    s->max = (int)max;
    s->count = (int)initial;
    return s;
}

void vSemaphoreDelete(SemaphoreHandle_t s)
{
    if (!s) {
        return;
    }
    pthread_mutex_destroy(&s->m);
    pthread_cond_destroy(&s->c);
    free(s);
}

int xSemaphoreTake(SemaphoreHandle_t s, TickType_t wait)
{
    if (!s) {
        return pdFALSE;
    }
    if (s->is_mutex) {
        return pthread_mutex_lock(&s->m) == 0 ? pdTRUE : pdFALSE;
    }

    pthread_mutex_lock(&s->m);
    int ok = pdTRUE;
    if (wait == portMAX_DELAY) {
        while (s->count == 0) {
            pthread_cond_wait(&s->c, &s->m);
        }
    } else {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += wait / 1000;
        ts.tv_nsec += (long)(wait % 1000) * 1000000L;
        if (ts.tv_nsec >= 1000000000L) {
            ts.tv_sec++;
            ts.tv_nsec -= 1000000000L;
        }
        while (s->count == 0) {
            if (pthread_cond_timedwait(&s->c, &s->m, &ts) == ETIMEDOUT) {
                ok = pdFALSE;
                break;
            }
        }
    }
    if (ok == pdTRUE) {
        s->count--;
    }
    pthread_mutex_unlock(&s->m);
    return ok;
}

int xSemaphoreGive(SemaphoreHandle_t s)
{
    if (!s) {
        return pdFALSE;
    }
    if (s->is_mutex) {
        return pthread_mutex_unlock(&s->m) == 0 ? pdTRUE : pdFALSE;
    }
    pthread_mutex_lock(&s->m);
    if (s->count < s->max) {
        s->count++;
    }
    pthread_cond_signal(&s->c);
    pthread_mutex_unlock(&s->m);
    return pdTRUE;
}

int xSemaphoreTakeRecursive(SemaphoreHandle_t s, TickType_t w)
{
    return xSemaphoreTake(s, w);
}
int xSemaphoreGiveRecursive(SemaphoreHandle_t s)
{
    return xSemaphoreGive(s);
}

/* Powering off on the host would end the simulator mid-screenshot. Say so and
 * keep running: the point of --shot power is to LOOK at the curtain. */
#include <stdio.h>
void esp_deep_sleep_start(void)
{
    printf("I sim: deep sleep requested (the device would be off now)\n");
}

#include "esp_app_desc.h"

const esp_app_desc_t *esp_app_get_description(void)
{
    static const esp_app_desc_t d = {
        .version = "simulator",
        .project_name = "aether",
        .date = __DATE__,
        .time = __TIME__,
    };
    return &d;
}
