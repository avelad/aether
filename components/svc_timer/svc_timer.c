#include "svc_timer.h"

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "os_ring.h"

static SemaphoreHandle_t s_wake;    /* a command arrived: recompute the wait */
static SemaphoreHandle_t s_lock;    /* guards the 64-bit fields below */
static TaskHandle_t s_task;

static svc_timer_state_t s_state = SVC_TIMER_IDLE;
static int64_t s_deadline_us;       /* while running; kept once it fires */
static int64_t s_remaining_ms;      /* while paused */
static int64_t s_total_ms;
static void (*s_ring_cb)(void);

static void lock(void)
{
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
}
static void unlock(void)
{
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
}
static void kick(void)
{
    if (s_wake) {
        xSemaphoreGive(s_wake);
    }
}

/* Caller holds the lock. */
static int64_t remaining_locked(void)
{
    if (s_state == SVC_TIMER_RUNNING) {
        int64_t left = (s_deadline_us - esp_timer_get_time()) / 1000;
        return left > 0 ? left : 0;
    }
    if (s_state == SVC_TIMER_PAUSED) {
        return s_remaining_ms;
    }
    return 0;
}

/* Runs on this task, at priority 5 -- above LVGL's 4 -- so it must not take
 * os_ui_lock() (AGENTS.md: the mutex would lend LVGL our priority and starve
 * the audio tasks on its core). It only tells os_ring, through the app's callback, which does the waking, the tone
 * through Silent and the buzz on the LVGL task itself. */
static void fire(void)
{
    if (s_ring_cb) {
        s_ring_cb();
    }
}

static void worker(void *arg)
{
    (void)arg;
    for (;;) {
        lock();
        svc_timer_state_t st = s_state;
        int64_t wait = remaining_locked();
        unlock();

        if (st != SVC_TIMER_RUNNING) {
            xSemaphoreTake(s_wake, portMAX_DELAY);   /* nothing to count */
            continue;
        }

        if (wait <= 0) {
            lock();
            /* Re-check under the lock: a cancel may have landed in between. */
            bool still = (s_state == SVC_TIMER_RUNNING);
            if (still) {
                s_state = SVC_TIMER_FIRED;
            }
            unlock();
            if (still) {
                fire();
            }
            continue;
        }

        /* Woken early by a command, or the wait expires and the next pass
         * fires. Either way the deadline is absolute, so a late wake-up costs
         * accuracy nothing. */
        xSemaphoreTake(s_wake, pdMS_TO_TICKS((uint32_t)wait));
    }
}

void svc_timer_init(void)
{
    if (s_task) {
        return;
    }
    if (!s_wake) {
        s_wake = xSemaphoreCreateBinary();
    }
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
    xTaskCreatePinnedToCore(worker, "timer", 3584, NULL, 5, &s_task, 1);
}

void svc_timer_start(uint32_t seconds)
{
    if (seconds == 0) {
        return;
    }
    os_ring_clear(OS_RING_TIMER);   /* restarting answers a ring */
    lock();
    s_total_ms = (int64_t)seconds * 1000;
    s_deadline_us = esp_timer_get_time() + s_total_ms * 1000;
    s_remaining_ms = s_total_ms;
    s_state = SVC_TIMER_RUNNING;
    unlock();
    kick();
}

void svc_timer_pause(void)
{
    lock();
    if (s_state == SVC_TIMER_RUNNING) {
        s_remaining_ms = remaining_locked();
        s_state = SVC_TIMER_PAUSED;
    }
    unlock();
    kick();
}

void svc_timer_resume(void)
{
    lock();
    if (s_state == SVC_TIMER_PAUSED && s_remaining_ms > 0) {
        s_deadline_us = esp_timer_get_time() + s_remaining_ms * 1000;
        s_state = SVC_TIMER_RUNNING;
    }
    unlock();
    kick();
}

void svc_timer_cancel(void)
{
    os_ring_clear(OS_RING_TIMER);
    lock();
    s_state = SVC_TIMER_IDLE;
    s_remaining_ms = 0;
    s_total_ms = 0;
    unlock();
    kick();
}

void svc_timer_ack(void)
{
    os_ring_clear(OS_RING_TIMER);
    lock();
    if (s_state == SVC_TIMER_FIRED) {
        s_state = SVC_TIMER_IDLE;
    }
    unlock();
    kick();
}

svc_timer_state_t svc_timer_state(void)
{
    lock();
    svc_timer_state_t st = s_state;
    unlock();
    return st;
}

int64_t svc_timer_remaining_ms(void)
{
    lock();
    int64_t v = remaining_locked();
    unlock();
    return v;
}

int64_t svc_timer_total_ms(void)
{
    lock();
    int64_t v = s_total_ms;
    unlock();
    return v;
}

void svc_timer_repeat(void)
{
    lock();
    int64_t total = s_total_ms;
    unlock();
    if (total > 0) {
        svc_timer_start((uint32_t)(total / 1000));
    }
}

int64_t svc_timer_overtime_ms(void)
{
    lock();
    int64_t v = 0;
    if (s_state == SVC_TIMER_FIRED) {
        /* The deadline is left where it was when it fired, so this is simply
         * how long it has been ringing unanswered. */
        v = (esp_timer_get_time() - s_deadline_us) / 1000;
        if (v < 0) {
            v = 0;
        }
    }
    unlock();
    return v;
}

void svc_timer_set_ring_cb(void (*cb)(void))
{
    s_ring_cb = cb;
}
