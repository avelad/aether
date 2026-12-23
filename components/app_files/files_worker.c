#include "files_worker.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "board.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#ifdef ESP_PLATFORM
#include "freertos/idf_additions.h"
#endif
#include "os_storage.h"

#define TEXT_LIMIT 16384
static SemaphoreHandle_t s_lock, s_wake;
static TaskHandle_t s_task;
EXT_RAM_BSS_ATTR static struct {
    files_job_t *pending[FILES_JOB_COUNT];
    files_result_t ready[FILES_JOB_COUNT];
    bool available[FILES_JOB_COUNT], cancel;
    unsigned epoch[FILES_JOB_COUNT];
    size_t bytes;
    int completed;
} s_work;

void files_worker_clear(files_result_t *result)
{
    free(result->entries);
    free(result->text);
    memset(result, 0, sizeof *result);
}
static void free_job(files_job_t *job)
{
    if (job) {
        free(job->sources);
        free(job);
    }
}
static bool stale(void *user)
{
    files_job_t *job = user;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool cancel = job->epoch != s_work.epoch[job->kind] || (job->kind == FILES_OPERATION && s_work.cancel);
    xSemaphoreGive(s_lock);
    return cancel;
}
static void copied(size_t bytes, void *user)
{
    (void)user;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_work.bytes += bytes;
    xSemaphoreGive(s_lock);
    vTaskDelay(1);
}
static void collect(const os_dir_entry_t *entry, void *user)
{
    files_result_t *result = user;
    if (result->error) {
        return;
    }
    if (result->count == result->capacity) {
        int capacity = result->capacity ? result->capacity * 2 : 64;
        files_entry_t *entries =
            heap_caps_realloc(result->entries, (size_t)capacity * sizeof *entries, MALLOC_CAP_SPIRAM);
        if (!entries) {
            result->error = ENOMEM;
            return;
        }
        result->entries = entries;
        result->capacity = capacity;
    }
    files_entry_t *out = &result->entries[result->count++];
    memset(out, 0, sizeof *out);
    strlcpy(out->name, entry->name, sizeof out->name);
    out->directory = entry->isdir;
    out->size = entry->size;
    out->mtime = entry->mtime;
}
static void read_text(files_job_t *job, files_result_t *result)
{
    FILE *file = fopen(job->path, "rb");
    if (!file) {
        result->error = errno ? errno : EIO;
        return;
    }
    result->text = heap_caps_malloc(TEXT_LIMIT + 1, MALLOC_CAP_SPIRAM);
    if (!result->text) {
        result->error = ENOMEM;
        fclose(file);
        return;
    }
    size_t got = fread(result->text, 1, TEXT_LIMIT, file);
    result->binary = memchr(result->text, 0, got) != NULL;
    result->truncated = got == TEXT_LIMIT && fgetc(file) != EOF;
    if (ferror(file)) {
        result->error = EIO;
    }
    fclose(file);
    /* Do not end a limited preview halfway through a UTF-8 sequence. */
    if (result->truncated && got) {
        size_t start = got - 1;
        while (start && ((unsigned char)result->text[start] & 0xc0) == 0x80) {
            start--;
        }
        unsigned char lead = (unsigned char)result->text[start];
        size_t need;
        if (lead < 0x80) {
            need = 1;
        } else if (lead < 0xe0) {
            need = 2;
        } else if (lead < 0xf0) {
            need = 3;
        } else {
            need = 4;
        }
        if (start + need > got) {
            got = start;
        }
    }
    result->text[got] = 0;
}
static void operate(files_job_t *job, files_result_t *result)
{
    file_ops_context_t ctx = {.cancelled = stale, .progress = copied, .user = job};
    if (job->operation == FILES_MKDIR) {
        result->error = file_ops_card_path(job->destination) ? file_ops_mkdir(job->destination) : EINVAL;
        result->completed = result->error ? 0 : 1;
        return;
    }
    char *target = malloc(FILE_OPS_PATH_MAX);
    if (!target) {
        result->error = ENOMEM;
        return;
    }
    for (int i = 0; i < job->count; i++) {
        if (stale(job)) {
            result->error = ECANCELED;
            break;
        }
        strlcpy(result->path, job->sources[i], sizeof result->path);
        if (!file_ops_card_path(job->sources[i])) {
            result->error = EINVAL;
            break;
        }
        if (job->operation == FILES_DELETE) {
            result->error = file_ops_delete(job->sources[i], &ctx);
        } else {
            if (job->operation == FILES_RENAME) {
                strlcpy(target, job->destination, FILE_OPS_PATH_MAX);
            } else {
                const char *name = strrchr(job->sources[i], '/');
                result->error = file_ops_join(
                    job->destination, name ? name + 1 : job->sources[i], target, FILE_OPS_PATH_MAX);
            }
            if (!result->error && !file_ops_card_path(target)) {
                result->error = EINVAL;
            }
            if (!result->error) {
                result->error = job->operation == FILES_COPY ? file_ops_copy(job->sources[i], target, &ctx)
                                                             : file_ops_move(job->sources[i], target);
            }
        }
        if (result->error) {
            break;
        }
        result->completed++;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_work.completed = result->completed;
        xSemaphoreGive(s_lock);
        copied(0, job);
    }
    free(target);
}
/* The worker's stack is in PSRAM, and a task whose stack is there must never
 * reach the flash: ESP-IDF turns the cache off for a flash operation and
 * asserts that the stack is in internal RAM. /store is littlefs on the flash,
 * so this worker serves the card and nothing else. Listings and previews are
 * checked here; an operation carries no `path`, and operate() checks each of
 * its sources and targets with file_ops_card_path() instead. */
static bool on_card(const char *path)
{
    const size_t n = sizeof OS_SD_ROOT - 1;
    return !strncmp(path, OS_SD_ROOT, n) && (path[n] == '\0' || path[n] == '/');
}

static void worker(void *arg)
{
    (void)arg;
    for (;;) {
        xSemaphoreTake(s_wake, portMAX_DELAY);
        for (;;) {
            files_job_t *job = NULL;
            xSemaphoreTake(s_lock, portMAX_DELAY);
            /* Mutations precede listings and previews. */
            for (int i = FILES_JOB_COUNT - 1; i >= 0; i--) {
                if (s_work.pending[i]) {
                    job = s_work.pending[i];
                    s_work.pending[i] = NULL;
                    break;
                }
            }
            xSemaphoreGive(s_lock);
            if (!job) {
                break;
            }
            files_result_t result = {.epoch = job->epoch};
            strlcpy(result.path, job->path, sizeof result.path);
            if (stale(job)) {
                result.error = ECANCELED;
            } else if (job->kind != FILES_OPERATION && !on_card(job->path)) {
                result.error = EACCES;
            } else if (!board_sd_mounted()) {
                result.error = ENODEV;
            } else if (job->kind == FILES_SCAN) {
                if (os_dirwalk(job->path, collect, &result) < 0) {
                    result.error = errno ? errno : EIO;
                }
            } else if (job->kind == FILES_TEXT) {
                read_text(job, &result);
            } else {
                operate(job, &result);
            }
            xSemaphoreTake(s_lock, portMAX_DELAY);
            if (job->epoch == s_work.epoch[job->kind]) {
                files_worker_clear(&s_work.ready[job->kind]);
                s_work.ready[job->kind] = result;
                memset(&result, 0, sizeof result);
                s_work.available[job->kind] = true;
            }
            xSemaphoreGive(s_lock);
            files_worker_clear(&result);
            free_job(job);
        }
    }
}
bool files_worker_init(void)
{
    if (s_task) {
        return true;
    }
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
    }
    if (!s_wake) {
        s_wake = xSemaphoreCreateBinary();
    }
    if (!s_lock || !s_wake) {
        return false;
    }
#ifdef ESP_PLATFORM
    /* 16 KB that would otherwise sit in the internal RAM the DMA engines
     * share, for a task that waits on the card nearly all the time. */
    return xTaskCreatePinnedToCoreWithCaps(worker, "files_io", 16384, NULL, 2, &s_task, 1, MALLOC_CAP_SPIRAM) ==
           pdPASS;
#else
    return xTaskCreatePinnedToCore(worker, "files_io", 16384, NULL, 2, &s_task, 1) == pdPASS;
#endif
}
bool files_worker_submit(files_job_t *job)
{
    if (!job) {
        return false;
    }
    if (!s_task) {
        free_job(job);
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    job->epoch = ++s_work.epoch[job->kind];
    free_job(s_work.pending[job->kind]);
    s_work.pending[job->kind] = job;
    files_worker_clear(&s_work.ready[job->kind]);
    s_work.available[job->kind] = false;
    if (job->kind == FILES_OPERATION) {
        s_work.cancel = false;
        s_work.bytes = 0;
        s_work.completed = 0;
    }
    xSemaphoreGive(s_lock);
    xSemaphoreGive(s_wake);
    return true;
}
bool files_worker_take(files_job_kind_t kind, files_result_t *out)
{
    if (!s_lock) {
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool available = s_work.available[kind];
    if (available) {
        *out = s_work.ready[kind];
        memset(&s_work.ready[kind], 0, sizeof *out);
        s_work.available[kind] = false;
    }
    xSemaphoreGive(s_lock);
    return available;
}
void files_worker_cancel_all(void)
{
    if (!s_lock) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < FILES_JOB_COUNT; i++) {
        s_work.epoch[i]++;
        free_job(s_work.pending[i]);
        s_work.pending[i] = NULL;
        files_worker_clear(&s_work.ready[i]);
        s_work.available[i] = false;
    }
    s_work.cancel = true;
    xSemaphoreGive(s_lock);
}
void files_worker_cancel_operation(void)
{
    if (!s_lock) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_work.cancel = true;
    xSemaphoreGive(s_lock);
}
size_t files_worker_bytes(void)
{
    if (!s_lock) {
        return 0;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    size_t bytes = s_work.bytes;
    xSemaphoreGive(s_lock);
    return bytes;
}
int files_worker_completed(void)
{
    if (!s_lock) {
        return 0;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int n = s_work.completed;
    xSemaphoreGive(s_lock);
    return n;
}
