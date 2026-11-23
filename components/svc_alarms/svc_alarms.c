#include "svc_alarms.h"

#include <string.h>
#include <time.h>

#include "board.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"
#include "os_ring.h"
#include "os_store.h"
#include "esp_attr.h"

#define STORE_PATH OS_STORE_ROOT "/alarms.bin"
/* Bumped whenever the record layout changes; an older file is discarded rather
 * than misread, which for 24 records is a fair trade against a migration path. */
#define STORE_MAGIC 0x414C524DU   /* "ALRM" */
#define STORE_VER   2   /* 2 added the per-alarm vibrate flag */

#define TICK_MS 1000          /* the wall clock only moves in seconds */

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t count;
    alarm_t items[ALARM_MAX];
} store_blob_t;

static SemaphoreHandle_t s_lock;
static TaskHandle_t s_task;

EXT_RAM_BSS_ATTR static alarm_t s_list[ALARM_MAX];
static int s_count;
static int s_snooze_min = 9;      /* the traditional nine minutes */

static int s_next_index = -1;
static int32_t s_next_in = -1;
static bool s_ringing;
static int s_ring_index = -1;
static int64_t s_snooze_until_us;     /* 0 unless snoozed */
static int s_snooze_index = -1;   /* which alarm is snoozed */
static void (*s_ring_cb)(int index, bool vibrate);

/* The last minute we evaluated, so a tick inside the same minute cannot fire
 * the same alarm twice. */
static int s_last_min = -1;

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

/* --- persistence --- */

static void prefs_load(void)
{
    nvs_handle_t h;
    if (nvs_open("alarms", NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    int32_t v;
    if (nvs_get_i32(h, "snooze", &v) == ESP_OK && v >= 1 && v <= 60) {
        s_snooze_min = (int)v;
    }
    nvs_close(h);
}

static void prefs_save(void)
{
    nvs_handle_t h;
    if (nvs_open("alarms", NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    nvs_set_i32(h, "snooze", (int32_t)s_snooze_min);
    nvs_commit(h);
    nvs_close(h);
}

static void store_load(void)
{
    store_blob_t b;
    int n = os_store_read(STORE_PATH, &b, sizeof(b));
    if (n != (int)sizeof(b)) {
        return;
    }
    if (b.magic != STORE_MAGIC || b.version != STORE_VER) {
        return;
    }
    if (b.count > ALARM_MAX) {
        return;
    }
    s_count = b.count;
    memcpy(s_list, b.items, sizeof(s_list));
    /* Never trust a file: a corrupt record would otherwise schedule nonsense. */
    for (int i = 0; i < s_count; i++) {
        if (s_list[i].hour > 23) {
            s_list[i].hour = 0;
        }
        if (s_list[i].minute > 59) {
            s_list[i].minute = 0;
        }
        s_list[i].days &= ALARM_EVERY_DAY;
        s_list[i].label[ALARM_LABEL_MAX - 1] = '\0';
    }
}

static void store_save(void)
{
    store_blob_t b = {0};
    b.magic = STORE_MAGIC;
    b.version = STORE_VER;
    b.count = (uint16_t)s_count;
    memcpy(b.items, s_list, sizeof(b.items));
    os_store_write(STORE_PATH, &b, sizeof(b));
}

/* --- scheduling --- */

static bool wall_now(alarm_now_t *out)
{
    time_t t = time(NULL);
    struct tm lt;
    localtime_r(&t, &lt);
    if (lt.tm_year + 1900 < 2020) {
        return false;   /* clock never set: do not guess */
    }
    out->wday = lt.tm_wday;
    out->hour = lt.tm_hour;
    out->minute = lt.tm_min;
    out->second = lt.tm_sec;
    return true;
}

/* Re-arm the chip for whichever alarm is next. It holds exactly one, so this is
 * the "software programming of the next" the hardware cannot do itself. Its
 * only job is to be a second opinion; nothing here depends on it firing. */
static void rtc_rearm(void)
{
    if (s_next_index < 0) {
        board_rtc_alarm_clear();
        return;
    }
    const alarm_t *a = &s_list[s_next_index];
    /* A repeating alarm with more than one day set cannot be expressed in one
     * RTC alarm, so it is armed daily and the schedule decides on the day. */
    bool one_day = (a->days != 0) && ((a->days & (a->days - 1)) == 0);
    int wday = 0;
    if (one_day) {
        for (int i = 0; i < 7; i++) {
            if (a->days & (1u << i)) {
                wday = i;
            }
        }
    }
    board_rtc_alarm_set(a->hour, a->minute, wday, one_day);
}

static void recompute_locked(void)
{
    alarm_now_t now;
    if (!wall_now(&now)) {
        s_next_in = -1;
        s_next_index = -1;
        return;
    }
    s_next_in = alarm_next_due(s_list, s_count, &now, &s_next_index);
    rtc_rearm();
}

static void recompute(void)
{
    lock();
    recompute_locked();
    unlock();
}

/* --- ringing --- */

static void fire(int index)
{
    s_ringing = true;
    s_ring_index = index;
    s_snooze_until_us = 0;

    /* The screen, the tone through Silent, the buzz, the hold that keeps the
     * screen lit and the player stopping first all belong to os_ring now; the
     * app hands it what to draw. This only says that it is time, and whether
     * THIS alarm buzzes -- per alarm, not per device: a silent-but-buzzing
     * alarm is the whole point for some people and useless noise for others. */
    if (s_ring_cb) {
        s_ring_cb(index, s_list[index].vibrate);
    }
}

static void stop_ringing(void)
{
    s_ringing = false;
    s_ring_index = -1;
    /* The tone stops and the screen goes back to the user's timeout, counting
     * from now -- unless the timer is ringing behind us. */
    os_ring_clear(OS_RING_ALARM);
}

/* --- the worker --- */

/* The first enabled alarm due at this minute, or -1. */
static int alarm_due(const alarm_now_t *now)
{
    for (int i = 0; i < s_count; i++) {
        const alarm_t *a = &s_list[i];
        if (!a->enabled) {
            continue;
        }
        if (a->hour != now->hour || a->minute != now->minute) {
            continue;
        }
        if (a->days != 0 && !(a->days & (1u << now->wday))) {
            continue;
        }
        return i;
    }
    return -1;
}
/* A snooze that has run out rings again. True while one is pending: then
 * nothing else is scheduled. */
static bool snooze_tick(void)
{
    if (s_snooze_until_us == 0) {
        return false;
    }
    if (esp_timer_get_time() >= s_snooze_until_us) {
        int idx = s_snooze_index;
        s_snooze_until_us = 0;
        s_snooze_index = -1;
        if (idx >= 0 && idx < s_count) {
            fire(idx);
        }
    }
    return true;
}
/* One evaluation per minute. Two things depend on it: an alarm cannot fire
 * twice within its own minute, and the recompute that follows a midnight
 * rollover happens exactly once. */
static void minute_tick(const alarm_now_t *now)
{
    if (now->minute == s_last_min) {
        return;
    }
    s_last_min = now->minute;
    const int idx = alarm_due(now);
    if (idx >= 0) {
        if (alarm_is_one_shot(&s_list[idx])) {
            s_list[idx].enabled = false; /* it has had its moment */
            store_save();
        }
        fire(idx);
    }
    recompute_locked();
}
static void alarms_task(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(TICK_MS));

        lock();
        alarm_now_t now;
        const bool have_clock = wall_now(&now);
        /* Nothing to schedule while it is going off; the user decides. */
        if (!s_ringing && !snooze_tick() && have_clock) {
            minute_tick(&now);
        }
        unlock();
    }
}

/* --- API --- */

void svc_alarms_init(void)
{
    if (s_task) {
        return;
    }
    s_lock = xSemaphoreCreateMutex();
    prefs_load();
    store_load();
    recompute();
    xTaskCreatePinnedToCore(alarms_task, "alarms", 4096, NULL, 4, &s_task, 1);
}

int svc_alarms_count(void)
{
    return s_count;
}

bool svc_alarms_get(int index, alarm_t *out)
{
    if (index < 0 || index >= s_count || !out) {
        return false;
    }
    lock();
    *out = s_list[index];
    unlock();
    return true;
}

int svc_alarms_add(const alarm_t *a)
{
    if (!a) {
        return -1;
    }
    lock();
    if (s_count >= ALARM_MAX) {
        unlock();
        return -1;
    }
    int i = s_count++;
    s_list[i] = *a;
    s_list[i].label[ALARM_LABEL_MAX - 1] = '\0';
    store_save();
    recompute_locked();
    unlock();
    return i;
}

bool svc_alarms_set(int index, const alarm_t *a)
{
    if (index < 0 || index >= s_count || !a) {
        return false;
    }
    lock();
    s_list[index] = *a;
    s_list[index].label[ALARM_LABEL_MAX - 1] = '\0';
    store_save();
    recompute_locked();
    unlock();
    return true;
}

bool svc_alarms_remove(int index)
{
    if (index < 0 || index >= s_count) {
        return false;
    }
    lock();
    for (int i = index; i + 1 < s_count; i++) {
        s_list[i] = s_list[i + 1];
    }
    s_count--;
    memset(&s_list[s_count], 0, sizeof(s_list[s_count]));
    store_save();
    recompute_locked();
    unlock();
    return true;
}

bool svc_alarms_set_enabled(int index, bool on)
{
    if (index < 0 || index >= s_count) {
        return false;
    }
    lock();
    s_list[index].enabled = on;
    store_save();
    recompute_locked();
    unlock();
    return true;
}

int32_t svc_alarms_next_in(void)
{
    return s_next_in;
}
int svc_alarms_next_index(void)
{
    return s_next_index;
}
int svc_alarms_ringing_index(void)
{
    return s_ring_index;
}

void svc_alarms_snooze(void)
{
    lock();
    if (s_ringing) {
        /* Remember WHO to re-ring before stop_ringing() clears it. Reading it
         * back afterwards would snooze alarm 0 no matter which one went off. */
        s_snooze_index = s_ring_index;
        s_snooze_until_us = esp_timer_get_time() + (int64_t)alarm_snooze_seconds(s_snooze_min) * 1000000LL;
        stop_ringing();
    }
    unlock();
}

void svc_alarms_dismiss(void)
{
    lock();
    s_snooze_until_us = 0;
    s_snooze_index = -1;
    stop_ringing();
    recompute_locked();
    unlock();
}

void svc_alarms_ring_now(int index)
{
    lock();
    if (index >= 0 && index < s_count && !s_ringing) {
        fire(index);
    }
    unlock();
}

int svc_alarms_snooze_minutes(void)
{
    return s_snooze_min;
}

void svc_alarms_set_snooze_minutes(int minutes)
{
    if (minutes < 1 || minutes > 60) {
        return;
    }
    lock();
    s_snooze_min = minutes;
    prefs_save();
    unlock();
}

void svc_alarms_set_ring_cb(void (*cb)(int index, bool vibrate))
{
    s_ring_cb = cb;
}
