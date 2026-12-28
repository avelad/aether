/*
 * What an external app holds, so unloading it leaves nothing behind.
 *
 * The export table (sdk/api_symbols.csv) resolves the names below to these
 * wrappers instead of the firmware functions, so every task, queue, LVGL
 * timer, pending lv_async_call, file, NVS handle, wake lock, radio session,
 * object on a top layer and heap block the app makes is recorded here, and its release
 * unrecords it. Sockets, TLS connections and requests are in appload_net.c,
 * appload_tls.c and appload_web.c. appload_track_end() releases whatever
 * on_destroy did not -- tasks first, so no app code is running while the rest
 * goes.
 *
 * One external app is loaded at a time (it is the foreground app), so the
 * records are global. App tasks call these concurrently, hence the mutex.
 *
 * The simulator's FreeRTOS is threads, which cannot be stopped from outside:
 * there app tasks are counted but keep running, and the simulator keeps the
 * app's code loaded for them (sim/appload_sim.c). It has no queues.
 *
 * Heap blocks carry a 16-byte header linking them into a list; a pointer
 * without the header (memory the firmware allocated) is passed to the real
 * free. Memory an app hands to the firmware still belongs to the app.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#ifdef ESP_PLATFORM
#include "esp_memory_utils.h"
#include "freertos/queue.h"
#endif
#include "lvgl.h"
#include "nvs.h"

#include "appload_lan.h"
#include "appload_net.h"
#include "appload_private.h"
#include "appload_web.h"
#include "os_modal.h"
#include "os_power.h"
#include "os_rf.h"

static const char *TAG = "appload";

#define TASKS  16
#define QUEUES 32
#define TIMERS 32
#define FILES  16
#define NVS    8
#define LAYERS 16

typedef struct block {
    struct block *prev, *next;
    uint32_t magic;
    uint32_t size;
} block_t; /* 16 bytes: keeps malloc's alignment */

#define BLOCK_MAGIC 0xA9B10C5Eu

typedef struct async_rec {
    struct async_rec *next;
    lv_async_cb_t cb;
    void *data;
} async_rec_t;

static SemaphoreHandle_t s_lock;
static bool s_active;
static block_t *s_blocks;
static size_t s_block_bytes;
static TaskHandle_t s_tasks[TASKS];
#ifdef ESP_PLATFORM
static QueueHandle_t s_queues[QUEUES];
#endif
static lv_timer_t *s_timers[TIMERS];
static FILE *s_files[FILES];
static nvs_handle_t s_nvs[NVS];
static lv_obj_t *s_layer_objs[LAYERS];
static async_rec_t *s_async;
static int s_wake;
/* os_rf has a session per radio, and a board has at most three. */
#define TRACK_RADIOS 4
static os_rf_session_t *s_radio[TRACK_RADIOS];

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

/* Puts `v` in the first free slot of `slots`; false when full. */
static bool slot_put(void **slots, size_t n, void *v)
{
    for (size_t i = 0; i < n; i++) {
        if (!slots[i]) {
            slots[i] = v;
            return true;
        }
    }
    return false;
}

static bool slot_take(void **slots, size_t n, const void *v)
{
    for (size_t i = 0; i < n; i++) {
        if (v && slots[i] == v) {
            slots[i] = NULL;
            return true;
        }
    }
    return false;
}

bool appload_track_begin(void)
{
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
    s_active = s_lock != NULL;
    appload_net_begin();
    appload_tls_begin();
    appload_web_begin();
    return s_active;
}

/* --- heap ------------------------------------------------------------------ */

static void *block_link(block_t *b, size_t n)
{
    if (!b) {
        return NULL;
    }
    b->magic = BLOCK_MAGIC;
    b->size = (uint32_t)n;
    lock();
    b->prev = NULL;
    b->next = s_blocks;
    if (s_blocks) {
        s_blocks->prev = b;
    }
    s_blocks = b;
    s_block_bytes += n;
    unlock();
    return b + 1;
}

static block_t *block_of(void *p)
{
    block_t *b = (block_t *)p - 1;
    return (p && b->magic == BLOCK_MAGIC) ? b : NULL;
}

static void block_unlink(block_t *b)
{
    lock();
    if (b->prev) {
        b->prev->next = b->next;
    } else {
        s_blocks = b->next;
    }
    if (b->next) {
        b->next->prev = b->prev;
    }
    s_block_bytes -= b->size;
    b->magic = 0;
    unlock();
}

void *appapi_heap_caps_malloc(size_t n, uint32_t caps)
{
    return n > SIZE_MAX - sizeof(block_t) ? NULL : block_link(heap_caps_malloc(n + sizeof(block_t), caps), n);
}

void *appapi_malloc(size_t n)
{
    return n > SIZE_MAX - sizeof(block_t) ? NULL : block_link(malloc(n + sizeof(block_t)), n);
}

void *appapi_calloc(size_t count, size_t size)
{
    if (size && count > SIZE_MAX / size) {
        return NULL;
    }
    void *p = appapi_malloc(count * size);
    if (p) {
        memset(p, 0, count * size);
    }
    return p;
}

void appapi_free(void *p)
{
    block_t *b = block_of(p);
    if (b) {
        block_unlink(b);
        free(b);
    } else if (p) {
        free(p);
    }
}

char *appapi_strdup(const char *s)
{
    const size_t n = strlen(s) + 1;
    char *p = appapi_malloc(n);
    return p ? memcpy(p, s, n) : NULL;
}

void *appapi_realloc(void *p, size_t n)
{
    if (!p) {
        return appapi_malloc(n);
    }
    if (!n) {
        appapi_free(p);
        return NULL;
    }
    block_t *b = block_of(p);
    if (!b) {
        return realloc(p, n);
    }
    void *q = appapi_malloc(n);
    if (q) {
        memcpy(q, p, b->size < n ? b->size : n);
        appapi_free(p);
    }
    return q;
}

/* --- tasks and queues --------------------------------------------------------- */

/* Plain int and uint32_t: BaseType_t and UBaseType_t are those on the P4, and
 * the simulator's FreeRTOS spells them that way. */
int appapi_task_create(TaskFunction_t fn, const char *name, uint32_t stack, void *arg, uint32_t prio,
    TaskHandle_t *out, int core)
{
    TaskHandle_t h = NULL;
    lock();
    const int ok = xTaskCreatePinnedToCore(fn, name, stack, arg, prio, &h, core);
    if (ok == pdPASS && !slot_put((void **)s_tasks, TASKS, h)) {
        ESP_LOGW(TAG, "more than %d app tasks: %s is not tracked", TASKS, name);
    }
#ifdef ESP_PLATFORM
    /* The low-power RAM is the heap's last resort and many times slower: the
     * task works, and what it does takes seconds. Locked, so it still exists. */
    if (ok == pdPASS && esp_ptr_in_rtc_dram_fast(pxTaskGetStackStart(h))) {
        ESP_LOGW(TAG, "no room for the %lu byte stack of %s in fast memory: it will run slowly",
            (unsigned long)stack, name);
    }
#endif
    unlock();
    if (out) {
        *out = h;
    }
    return ok;
}

void appapi_task_delete(TaskHandle_t h)
{
#ifdef ESP_PLATFORM
    TaskHandle_t target = h ? h : xTaskGetCurrentTaskHandle();
    lock();
    slot_take((void **)s_tasks, TASKS, target);
    unlock();
#else
    if (h) {
        lock();
        slot_take((void **)s_tasks, TASKS, h);
        unlock();
    }
#endif
    vTaskDelete(h);
}

#ifdef ESP_PLATFORM

static QueueHandle_t queue_track(QueueHandle_t q)
{
    if (q) {
        lock();
        if (!slot_put((void **)s_queues, QUEUES, q)) {
            ESP_LOGW(TAG, "more than %d app queues: one is not tracked", QUEUES);
        }
        unlock();
    }
    return q;
}

QueueHandle_t appapi_queue_create(UBaseType_t length, UBaseType_t item, uint8_t type)
{
    return queue_track(xQueueGenericCreate(length, item, type));
}

QueueHandle_t appapi_mutex_create(uint8_t type)
{
    return queue_track(xQueueCreateMutex(type));
}

QueueHandle_t appapi_counting_create(UBaseType_t max, UBaseType_t initial)
{
    return queue_track(xQueueCreateCountingSemaphore(max, initial));
}

void appapi_queue_delete(QueueHandle_t q)
{
    lock();
    slot_take((void **)s_queues, QUEUES, q);
    unlock();
    vQueueDelete(q);
}
#endif

/* --- LVGL (LVGL task only) ------------------------------------------------- */

lv_timer_t *appapi_timer_create(lv_timer_cb_t cb, uint32_t period, void *data)
{
    lv_timer_t *t = lv_timer_create(cb, period, data);
    if (t && !slot_put((void **)s_timers, TIMERS, t)) {
        ESP_LOGW(TAG, "more than %d app timers: one is not tracked", TIMERS);
    }
    return t;
}

void appapi_timer_delete(lv_timer_t *t)
{
    slot_take((void **)s_timers, TIMERS, t);
    lv_timer_delete(t);
}

static void async_run(void *p)
{
    async_rec_t *r = p;
    for (async_rec_t **pp = &s_async; *pp; pp = &(*pp)->next) {
        if (*pp == r) {
            *pp = r->next;
            break;
        }
    }
    lv_async_cb_t cb = r->cb;
    void *data = r->data;
    free(r);
    cb(data);
}

lv_result_t appapi_async_call(lv_async_cb_t cb, void *data)
{
    async_rec_t *r = malloc(sizeof *r);
    if (!r) {
        return LV_RESULT_INVALID;
    }
    *r = (async_rec_t){.next = s_async, .cb = cb, .data = data};
    if (lv_async_call(async_run, r) != LV_RESULT_OK) {
        free(r);
        return LV_RESULT_INVALID;
    }
    s_async = r;
    return LV_RESULT_OK;
}

lv_result_t appapi_async_cancel(lv_async_cb_t cb, void *data)
{
    lv_result_t res = LV_RESULT_INVALID;
    for (async_rec_t **pp = &s_async; *pp;) {
        async_rec_t *r = *pp;
        if (r->cb == cb && r->data == data) {
            *pp = r->next;
            lv_async_call_cancel(async_run, r);
            free(r);
            res = LV_RESULT_OK;
        } else {
            pp = &r->next;
        }
    }
    return res;
}

static void layer_obj_deleted(lv_event_t *e)
{
    slot_take((void **)s_layer_objs, LAYERS, lv_event_get_target_obj(e));
}

/* Objects under the app's root go with the root; one put straight on a top
 * layer would outlive the app, so it is recorded until it is deleted. */
lv_obj_t *appapi_obj_create(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    if (o && (parent == lv_layer_top() || parent == lv_layer_sys())) {
        if (slot_put((void **)s_layer_objs, LAYERS, o)) {
            lv_obj_add_event_cb(o, layer_obj_deleted, LV_EVENT_DELETE, NULL);
        }
    }
    return o;
}

/* --- files, NVS, power ---------------------------------------------------- */

FILE *appapi_fopen(const char *path, const char *mode)
{
    FILE *f = fopen(path, mode);
    if (f) {
        lock();
        if (!slot_put((void **)s_files, FILES, f)) {
            ESP_LOGW(TAG, "more than %d open app files: one is not tracked", FILES);
        }
        unlock();
    }
    return f;
}

int appapi_fclose(FILE *f)
{
    lock();
    slot_take((void **)s_files, FILES, f);
    unlock();
    return fclose(f);
}

/* An app's namespace is its id. NVS is the firmware's too ("wifi", "appload",
 * every service's), and a card app has no business in those; a longer id than
 * NVS's 15 characters gets no namespace at all and uses os_appdata.h. */
esp_err_t appapi_nvs_open(const char *ns, nvs_open_mode_t mode, nvs_handle_t *out)
{
    const char *id = appload_running_id();
    if (!ns || !id || strcmp(ns, id) != 0) {
        ESP_LOGW(TAG, "NVS namespace \"%s\" refused: an app may open only its own id", ns ? ns : "");
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = nvs_open(ns, mode, out);
    if (err == ESP_OK) {
        lock();
        for (int i = 0; i < NVS; i++) {
            if (!s_nvs[i]) {
                s_nvs[i] = *out;
                break;
            }
        }
        unlock();
    }
    return err;
}

void appapi_nvs_close(nvs_handle_t h)
{
    lock();
    for (int i = 0; i < NVS; i++) {
        if (h && s_nvs[i] == h) {
            s_nvs[i] = 0;
        }
    }
    unlock();
    nvs_close(h);
}

os_rf_err_t appapi_rf_open(int index, const os_rf_cfg_t *cfg, os_rf_session_t **out)
{
    const os_rf_err_t e = os_rf_open(index, cfg, out);
    if (e == OS_RF_OK) {
        lock();
        for (int i = 0; i < TRACK_RADIOS; i++) {
            if (!s_radio[i]) {
                s_radio[i] = *out;
                break;
            }
        }
        unlock();
    }
    return e;
}

void appapi_rf_close(os_rf_session_t *s)
{
    lock();
    for (int i = 0; s && i < TRACK_RADIOS; i++) {
        if (s_radio[i] == s) {
            s_radio[i] = NULL;
        }
    }
    unlock();
    os_rf_close(s);
}

void appapi_wake_lock(void)
{
    os_power_wake_lock();
    s_wake++;
}

void appapi_wake_unlock(void)
{
    if (s_wake > 0) {
        s_wake--;
        os_power_wake_unlock();
    }
}

/* --- release ---------------------------------------------------------------- */

static bool timer_alive(lv_timer_t *t)
{
    for (lv_timer_t *i = lv_timer_get_next(NULL); i; i = lv_timer_get_next(i)) {
        if (i == t) {
            return true;
        }
    }
    return false;
}

void appload_track_end(appload_leftovers_t *out)
{
    appload_leftovers_t left = {0};
    /* Out of the network before they are stopped: a task deleted inside lwIP
     * leaves it writing to a stack that is gone (appload_net.c). */
    const bool all_out = appload_net_quiesce();
    /* Stop app code first: nothing below may race a running app task. */
    lock();
    for (int i = 0; i < TASKS; i++) {
        if (s_tasks[i]) {
#ifdef ESP_PLATFORM
            if (!all_out && appload_net_inside(s_tasks[i])) {
                vTaskSuspend(s_tasks[i]); /* for good: its stack has to stay */
            } else {
                vTaskDelete(s_tasks[i]);
            }
#else
            vTaskDelete(s_tasks[i]);
#endif
            s_tasks[i] = NULL;
            left.tasks++;
        }
    }
    unlock();
    for (int i = 0; i < TIMERS; i++) {
        if (s_timers[i] && timer_alive(s_timers[i])) {
            lv_timer_delete(s_timers[i]);
            left.timers++;
        }
        s_timers[i] = NULL;
    }
    while (s_async) {
        async_rec_t *r = s_async;
        s_async = r->next;
        lv_async_call_cancel(async_run, r);
        free(r);
        left.asyncs++;
    }
    for (int i = 0; i < LAYERS; i++) {
        lv_obj_t *o = s_layer_objs[i];
        s_layer_objs[i] = NULL;
        if (o) {
            lv_obj_delete(o);
            left.objects++;
        }
    }
    if (os_modal_is_open()) {
        os_modal_close();
        left.objects++;
    }
    for (int i = 0; i < FILES; i++) {
        if (s_files[i]) {
            fclose(s_files[i]);
            s_files[i] = NULL;
            left.files++;
        }
    }
    for (int i = 0; i < NVS; i++) {
        if (s_nvs[i]) {
            nvs_close(s_nvs[i]);
            s_nvs[i] = 0;
            left.files++;
        }
    }
#ifdef ESP_PLATFORM
    for (int i = 0; i < QUEUES; i++) {
        if (s_queues[i]) {
            vQueueDelete(s_queues[i]);
            s_queues[i] = NULL;
            left.queues++;
        }
    }
#endif
    while (s_wake > 0) {
        s_wake--;
        os_power_wake_unlock();
        left.wake_locks++;
    }
    /* After the tasks: none of them is in os_rf_read() any more. */
    for (int i = 0; i < TRACK_RADIOS; i++) {
        if (s_radio[i]) {
            os_rf_close(s_radio[i]);
            s_radio[i] = NULL;
            left.radios++;
        }
    }
    left.requests = appload_web_end(all_out);
    appload_lan_end();
    left.tls = appload_tls_end(all_out);
    left.sockets = appload_net_end();
    lock();
    left.block_bytes = s_block_bytes;
    while (s_blocks) {
        block_t *b = s_blocks;
        s_blocks = b->next;
        b->magic = 0;
        free(b);
        left.blocks++;
    }
    s_block_bytes = 0;
    s_active = false;
    unlock();
    if (out) {
        *out = left;
    }
}
