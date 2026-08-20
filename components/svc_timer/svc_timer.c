#include "svc_timer.h"

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "os_audio.h"
#include "os_haptic.h"
#include "os_i18n.h"
#include "os_notify.h"
#include "os_power.h"
#include "os_ui.h"

static const char *const TITLE[OS_LANG_COUNT] = {
    [OS_LANG_EN] = "Timer",      [OS_LANG_ES] = "Temporizador",
    [OS_LANG_FR] = "Minuteur",   [OS_LANG_DE] = "Timer",
    [OS_LANG_IT] = "Timer",      [OS_LANG_PT] = "Temporizador",
};
static const char *const BODY[OS_LANG_COUNT] = {
    [OS_LANG_EN] = "Time is up", [OS_LANG_ES] = "Se acabó el tiempo",
    [OS_LANG_FR] = "Temps écoulé", [OS_LANG_DE] = "Zeit abgelaufen",
    [OS_LANG_IT] = "Tempo scaduto", [OS_LANG_PT] = "Acabou o tempo",
};

static const char *pick(const char *const t[])
{
    const char *s = t[os_i18n_lang()];
    return s ? s : t[OS_LANG_EN];
}

static SemaphoreHandle_t s_wake;    /* a command arrived: recompute the wait */
static SemaphoreHandle_t s_lock;    /* guards the 64-bit fields below */
static TaskHandle_t      s_task;

static svc_timer_state_t s_state = SVC_TIMER_IDLE;
static int64_t s_deadline_us;       /* while running */
static int64_t s_remaining_ms;      /* while paused */
static int64_t s_total_ms;

static void lock(void)   { if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY); }
static void unlock(void) { if (s_lock) xSemaphoreGive(s_lock); }
static void kick(void)   { if (s_wake) xSemaphoreGive(s_wake); }

/* Caller holds the lock. */
static int64_t remaining_locked(void)
{
    if (s_state == SVC_TIMER_RUNNING) {
        int64_t left = (s_deadline_us - esp_timer_get_time()) / 1000;
        return left > 0 ? left : 0;
    }
    if (s_state == SVC_TIMER_PAUSED) return s_remaining_ms;
    return 0;
}

static void fire(void)
{
    os_notify_post("timer", OS_NOTE_ALERT, pick(TITLE), pick(BODY));

    /* The screen may be off, and set_screen() runs the lock screen's wake
     * callback, which touches LVGL. The UI mutex is recursive, so taking it
     * here is safe even though os_power reaches for it too. */
    os_ui_lock();
    os_power_wake();
    os_ui_unlock();

    if (os_audio_vibrate_allowed()) os_haptic_alert();
    os_audio_alert_start();   /* no-op unless the ringer is Sound */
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
            if (still) s_state = SVC_TIMER_FIRED;
            unlock();
            if (still) fire();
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
    if (s_task) return;
    if (!s_wake) s_wake = xSemaphoreCreateBinary();
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    xTaskCreatePinnedToCore(worker, "timer", 3584, NULL, 5, &s_task, 1);
}

void svc_timer_start(uint32_t seconds)
{
    if (seconds == 0) return;
    os_audio_alert_stop();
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
    os_audio_alert_stop();
    lock();
    s_state = SVC_TIMER_IDLE;
    s_remaining_ms = 0;
    s_total_ms = 0;
    unlock();
    kick();
}

void svc_timer_ack(void)
{
    os_audio_alert_stop();
    lock();
    if (s_state == SVC_TIMER_FIRED) s_state = SVC_TIMER_IDLE;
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
