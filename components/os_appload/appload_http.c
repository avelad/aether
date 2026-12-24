/* os_http.h, over os_fetch: one request for the running app, which
 * os_appload.c drops when it closes.
 *
 * The task is the firmware's, never the app's: a task deleted in the middle of
 * a TLS session leaks its socket and its memory. A request that is dropped
 * while it downloads therefore stays with the worker, which sees `drop` at the
 * next read, throws the text away and frees it; nothing of the app is reachable
 * from it. There is one worker, so a request made meanwhile waits for it, and
 * two TLS sessions never share the internal heap. */
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "appload_private.h"
#include "os_fetch.h"
#include "os_http.h"

static const char *TAG = "os_http";

#define STACK 8192 /* bytes; the TLS handshake alone is several KB */
#define PRIO  3    /* below LVGL */

typedef struct {
    atomic_bool drop; /* nobody wants it any more: the worker frees it */
    bool taken;       /* the worker has it */
    os_http_state_t state;
    int status;
    char *text;
    size_t cap;
    size_t len;
    char id[APPLOAD_ID_MAX];
    char url[OS_HTTP_URL_MAX];
} job_t;

/* Guards the two below and a job's fields, but not the text while it downloads. */
static SemaphoreHandle_t s_lock;
static job_t *s_job;   /* the app's request, or NULL */
static bool s_working; /* the worker exists and will look at s_job again */

static void job_free(job_t *j)
{
    if (j) {
        heap_caps_free(j->text);
        free(j);
    }
}

static os_http_state_t state_of(os_fetch_err_t err, int status)
{
    switch (err) {
    case OS_FETCH_OK:
        return OS_HTTP_OK;
    case OS_FETCH_E_OFFLINE:
        return OS_HTTP_E_OFFLINE;
    case OS_FETCH_E_TOO_BIG:
        return OS_HTTP_E_TOO_BIG;
    case OS_FETCH_E_MEMORY:
        return OS_HTTP_E_MEMORY;
    default: /* a 200 here is one that was cut short */
        return status && status != 200 ? OS_HTTP_E_STATUS : OS_HTTP_E_NO_ANSWER;
    }
}

static void worker(void *arg)
{
    (void)arg;
    for (;;) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        job_t *j = s_job;
        if (!j || j->taken || j->state != OS_HTTP_BUSY) {
            s_working = false;
            xSemaphoreGive(s_lock);
            break;
        }
        j->taken = true;
        xSemaphoreGive(s_lock);

        size_t len = 0;
        int status = 0;
        const os_fetch_err_t err = os_fetch_text(j->url, j->text, j->cap, &len, &status, &j->drop);
        ESP_LOGI(TAG, "%s: %s: HTTP %d, %u bytes, error %d", j->id, j->url, status, (unsigned)len, (int)err);

        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (atomic_load(&j->drop)) {
            job_free(j);
        } else {
            j->len = len;
            j->status = status;
            j->state = state_of(err, status);
        }
        xSemaphoreGive(s_lock);
    }
    vTaskDelete(NULL);
}

/* With the lock held. */
static void forget(void)
{
    job_t *j = s_job;
    s_job = NULL;
    if (j && j->taken && j->state == OS_HTTP_BUSY) {
        atomic_store(&j->drop, true);
    } else {
        job_free(j);
    }
}

bool os_http_get(const char *url, size_t max)
{
    if (!appload_running_uses("internet")) {
        ESP_LOGW(TAG, "refused: the manifest does not name \"internet\"");
        return false;
    }
    if (!url || strncasecmp(url, "https://", 8) != 0 || strlen(url) >= OS_HTTP_URL_MAX || !max ||
        max > OS_HTTP_MAX) {
        return false;
    }
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
    if (!s_lock) {
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_job && s_job->state == OS_HTTP_BUSY) {
        xSemaphoreGive(s_lock);
        return false;
    }
    forget();
    job_t *j = calloc(1, sizeof *j);
    if (j) {
        j->state = OS_HTTP_E_MEMORY;
        j->cap = max + 2; /* the NUL, and a byte that tells `max` from more */
        j->text = heap_caps_malloc(j->cap, MALLOC_CAP_SPIRAM);
        strlcpy(j->id, appload_running_id(), sizeof j->id);
        strlcpy(j->url, url, sizeof j->url);
        s_job = j;
    }
    const bool ready = j && j->text;
    if (ready && !s_working) {
        s_working = xTaskCreate(worker, "app_http", STACK, NULL, PRIO, NULL) == pdPASS;
    }
    const bool started = ready && s_working;
    if (started) {
        j->state = OS_HTTP_BUSY; /* the worker is waiting for the lock */
    }
    xSemaphoreGive(s_lock);
    return started;
}

bool os_http_result(os_http_t *out)
{
    if (!out || out->size < sizeof out->size) {
        return false;
    }
    os_http_t now = {.size = out->size};
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (s_job) {
            now.state = s_job->state;
            now.status = s_job->status;
        }
        if (now.state == OS_HTTP_OK) {
            now.text = s_job->text;
            now.len = s_job->len;
        }
        xSemaphoreGive(s_lock);
    }
    memcpy(out, &now, out->size < sizeof now ? out->size : sizeof now);
    return now.state == OS_HTTP_OK;
}

void os_http_stop(void)
{
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        forget();
        xSemaphoreGive(s_lock);
    }
}
