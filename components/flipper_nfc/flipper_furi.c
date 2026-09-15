/* Furi core concurrency, over ESP-IDF/FreeRTOS. See docs/FLIPPER-NFC-PORT.md.
 *
 * Thread flags are the NFC event system: the ISR and the timers raise flags and
 * the poller thread waits on them. FreeRTOS EventGroups give exactly the any/all
 * + clear + set-from-ISR semantics Furi's flags have, and the NFC stack has a
 * single event consumer, so one group carries them all. */
#include "furi.h"
#include "furi_hal_random.h"

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "esp_random.h"

/* --- kernel --------------------------------------------------------------- */

void furi_delay_ms(uint32_t ms) {
    if(ms == 0) {
        taskYIELD();
        return;
    }
    TickType_t ticks = pdMS_TO_TICKS(ms);
    vTaskDelay(ticks ? ticks : 1);
}

void furi_delay_us(uint32_t us) {
    esp_rom_delay_us(us);
}

bool furi_kernel_is_irq_or_masked(void) {
    return xPortInIsrContext() != pdFALSE;
}

/* --- thread flags: a single EventGroup for the NFC event consumer --------- */

static EventGroupHandle_t s_flags;

static EventGroupHandle_t flags_group(void) {
    if(s_flags == NULL) s_flags = xEventGroupCreate();
    return s_flags;
}

FuriThreadId furi_thread_get_current_id(void) {
    return (FuriThreadId)xTaskGetCurrentTaskHandle();
}

uint32_t furi_thread_flags_set(FuriThreadId thread_id, uint32_t flags) {
    (void)thread_id; /* one consumer -> one group */
    EventGroupHandle_t g = flags_group();
    if(g == NULL) return (uint32_t)FuriFlagErrorResource;

    if(furi_kernel_is_irq_or_masked()) {
        BaseType_t yield = pdFALSE;
        BaseType_t ok = xEventGroupSetBitsFromISR(g, flags, &yield);
        if(ok == pdPASS && yield == pdTRUE) portYIELD_FROM_ISR();
        return flags;
    }
    return xEventGroupSetBits(g, flags);
}

uint32_t furi_thread_flags_clear(uint32_t flags) {
    EventGroupHandle_t g = flags_group();
    if(g == NULL) return (uint32_t)FuriFlagErrorResource;
    return xEventGroupClearBits(g, flags);
}

uint32_t furi_thread_flags_get(void) {
    EventGroupHandle_t g = flags_group();
    if(g == NULL) return 0;
    return xEventGroupGetBits(g);
}

uint32_t furi_thread_flags_wait(uint32_t flags, uint32_t options, uint32_t timeout) {
    EventGroupHandle_t g = flags_group();
    if(g == NULL) return (uint32_t)FuriFlagErrorResource;

    const BaseType_t clear = (options & FuriFlagNoClear) ? pdFALSE : pdTRUE;
    const BaseType_t all = (options & FuriFlagWaitAll) ? pdTRUE : pdFALSE;
    const TickType_t to = (timeout == FuriWaitForever) ? portMAX_DELAY : pdMS_TO_TICKS(timeout);

    EventBits_t bits = xEventGroupWaitBits(g, flags, clear, all, to);
    const bool matched = all ? ((bits & flags) == flags) : ((bits & flags) != 0);
    return matched ? (uint32_t)(bits & flags) : (uint32_t)FuriFlagErrorTimeout;
}

/* --- mutex ---------------------------------------------------------------- */

struct FuriMutex {
    SemaphoreHandle_t sem;
    bool recursive;
};

FuriMutex* furi_mutex_alloc(FuriMutexType type) {
    FuriMutex* m = malloc(sizeof(FuriMutex));
    if(m == NULL) return NULL;
    m->recursive = (type == FuriMutexTypeRecursive);
    m->sem = m->recursive ? xSemaphoreCreateRecursiveMutex() : xSemaphoreCreateMutex();
    if(m->sem == NULL) {
        free(m);
        return NULL;
    }
    return m;
}

void furi_mutex_free(FuriMutex* instance) {
    if(instance == NULL) return;
    vSemaphoreDelete(instance->sem);
    free(instance);
}

FuriStatus furi_mutex_acquire(FuriMutex* instance, uint32_t timeout) {
    if(instance == NULL) return FuriStatusErrorParameter;
    const TickType_t to = (timeout == FuriWaitForever) ? portMAX_DELAY : pdMS_TO_TICKS(timeout);
    BaseType_t ok = instance->recursive ? xSemaphoreTakeRecursive(instance->sem, to) :
                                          xSemaphoreTake(instance->sem, to);
    return (ok == pdTRUE) ? FuriStatusOk : FuriStatusErrorTimeout;
}

FuriStatus furi_mutex_release(FuriMutex* instance) {
    if(instance == NULL) return FuriStatusErrorParameter;
    BaseType_t ok = instance->recursive ? xSemaphoreGiveRecursive(instance->sem) :
                                          xSemaphoreGive(instance->sem);
    return (ok == pdTRUE) ? FuriStatusOk : FuriStatusError;
}

FuriThreadId furi_mutex_get_owner(FuriMutex* instance) {
    if(instance == NULL) return NULL;
    return (FuriThreadId)xSemaphoreGetMutexHolder(instance->sem);
}

/* --- random --------------------------------------------------------------- */

void furi_hal_random_fill_buf(uint8_t* buf, uint32_t len) {
    esp_fill_random(buf, len);
}

uint32_t furi_hal_random_get(void) {
    return esp_random();
}
