/* Furi core concurrency, over ESP-IDF/FreeRTOS. See docs/apps/NFC.md.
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

void furi_delay_ms(uint32_t ms)
{
    if (ms == 0) {
        taskYIELD();
        return;
    }
    TickType_t ticks = pdMS_TO_TICKS(ms);
    vTaskDelay(ticks ? ticks : 1);
}

void furi_delay_us(uint32_t us)
{
    esp_rom_delay_us(us);
}

bool furi_kernel_is_irq_or_masked(void)
{
    return xPortInIsrContext() != pdFALSE;
}

/* --- thread flags: one EventGroup per task -------------------------------- */
/* Furi's thread flags are per-thread (CMSIS osThreadFlags). We cannot fold them
 * into a single group: the sync poller signals the caller thread from the worker
 * thread while the worker waits on its own furi_hal flags, and the bit values
 * collide. FreeRTOS task-notification index 0 and the single TLS pointer are
 * both already spoken for on this target, so we keep a small task->EventGroup
 * registry instead. A thread's group is created lazily the first time it waits,
 * clears or is targeted from task context (furi_hal_nfc_event_start clears its
 * flags before enabling the field, so the worker's group exists before the first
 * ISR set), and released when its FuriThread is freed. */

#define FURI_FLAG_MAX_THREADS 8

typedef struct {
    TaskHandle_t task;
    EventGroupHandle_t group;
} FuriFlagSlot;

static FuriFlagSlot s_slots[FURI_FLAG_MAX_THREADS];
static portMUX_TYPE s_slots_mux = portMUX_INITIALIZER_UNLOCKED;

/* Lookup only -- safe from ISR context. */
static EventGroupHandle_t flags_find(TaskHandle_t task)
{
    EventGroupHandle_t g = NULL;
    portENTER_CRITICAL_SAFE(&s_slots_mux);
    for (int i = 0; i < FURI_FLAG_MAX_THREADS; i++) {
        if (s_slots[i].task == task) {
            g = s_slots[i].group;
            break;
        }
    }
    portEXIT_CRITICAL_SAFE(&s_slots_mux);
    return g;
}

/* Find or create -- task context only (xEventGroupCreate allocates). */
static EventGroupHandle_t flags_ensure(TaskHandle_t task)
{
    EventGroupHandle_t g = flags_find(task);
    if (g != NULL) {
        return g;
    }

    g = xEventGroupCreate();
    if (g == NULL) {
        return NULL;
    }

    bool placed = false;
    portENTER_CRITICAL(&s_slots_mux);
    for (int i = 0; i < FURI_FLAG_MAX_THREADS; i++) {
        if (s_slots[i].task == NULL) {
            s_slots[i].task = task;
            s_slots[i].group = g;
            placed = true;
            break;
        }
    }
    portEXIT_CRITICAL(&s_slots_mux);

    if (!placed) {
        /* Table full -- should never happen with our thread count. */
        vEventGroupDelete(g);
        return NULL;
    }
    return g;
}

static void flags_release(TaskHandle_t task)
{
    EventGroupHandle_t g = NULL;
    portENTER_CRITICAL(&s_slots_mux);
    for (int i = 0; i < FURI_FLAG_MAX_THREADS; i++) {
        if (s_slots[i].task == task) {
            g = s_slots[i].group;
            s_slots[i].task = NULL;
            s_slots[i].group = NULL;
            break;
        }
    }
    portEXIT_CRITICAL(&s_slots_mux);
    if (g != NULL) {
        vEventGroupDelete(g);
    }
}

FuriThreadId furi_thread_get_current_id(void)
{
    return (FuriThreadId)xTaskGetCurrentTaskHandle();
}

uint32_t furi_thread_flags_set(FuriThreadId thread_id, uint32_t flags)
{
    TaskHandle_t task = (TaskHandle_t)thread_id;

    if (furi_kernel_is_irq_or_masked()) {
        EventGroupHandle_t g = flags_find(task);
        if (g == NULL) {
            return (uint32_t)FuriFlagErrorResource;
        }
        BaseType_t yield = pdFALSE;
        BaseType_t ok = xEventGroupSetBitsFromISR(g, flags, &yield);
        if (ok == pdPASS && yield == pdTRUE) {
            portYIELD_FROM_ISR();
        }
        return flags;
    }

    EventGroupHandle_t g = flags_ensure(task);
    if (g == NULL) {
        return (uint32_t)FuriFlagErrorResource;
    }
    return xEventGroupSetBits(g, flags);
}

uint32_t furi_thread_flags_clear(uint32_t flags)
{
    EventGroupHandle_t g = flags_ensure(xTaskGetCurrentTaskHandle());
    if (g == NULL) {
        return (uint32_t)FuriFlagErrorResource;
    }
    return xEventGroupClearBits(g, flags);
}

uint32_t furi_thread_flags_get(void)
{
    EventGroupHandle_t g = flags_find(xTaskGetCurrentTaskHandle());
    if (g == NULL) {
        return 0;
    }
    return xEventGroupGetBits(g);
}

uint32_t furi_thread_flags_wait(uint32_t flags, uint32_t options, uint32_t timeout)
{
    EventGroupHandle_t g = flags_ensure(xTaskGetCurrentTaskHandle());
    if (g == NULL) {
        return (uint32_t)FuriFlagErrorResource;
    }

    const BaseType_t clear = (options & FuriFlagNoClear) ? pdFALSE : pdTRUE;
    const BaseType_t all = (options & FuriFlagWaitAll) ? pdTRUE : pdFALSE;
    const TickType_t to = (timeout == FuriWaitForever) ? portMAX_DELAY : pdMS_TO_TICKS(timeout);

    EventBits_t bits = xEventGroupWaitBits(g, flags, clear, all, to);
    const bool matched = all ? ((bits & flags) == flags) : ((bits & flags) != 0);
    return matched ? (uint32_t)(bits & flags) : (uint32_t)FuriFlagErrorTimeout;
}

/* --- thread: the Nfc worker over a FreeRTOS task -------------------------- */

struct FuriThread {
    TaskHandle_t task;
    FuriThreadCallback callback;
    void *context;
    char name[16];
    size_t stack_size;
    UBaseType_t priority;
    SemaphoreHandle_t joined; /* given when the task function returns */
};

static void furi_thread_trampoline(void *arg)
{
    FuriThread *thread = arg;
    if (thread->callback) {
        thread->callback(thread->context);
    }
    /* Signal join, then wait to be deleted by furi_thread_join so our TCB and
     * flag slot are not reclaimed while join still holds our handle. */
    xSemaphoreGive(thread->joined);
    vTaskDelete(NULL);
}

FuriThread *furi_thread_alloc(void)
{
    FuriThread *thread = calloc(1, sizeof(FuriThread));
    if (thread == NULL) {
        return NULL;
    }
    thread->stack_size = 4096;
    thread->priority = FuriThreadPriorityNormal;
    thread->joined = xSemaphoreCreateBinary();
    if (thread->joined == NULL) {
        free(thread);
        return NULL;
    }
    return thread;
}

void furi_thread_free(FuriThread *thread)
{
    if (thread == NULL) {
        return;
    }
    vSemaphoreDelete(thread->joined);
    free(thread);
}

void furi_thread_set_name(FuriThread *thread, const char *name)
{
    if (name == NULL) {
        return;
    }
    strncpy(thread->name, name, sizeof(thread->name) - 1);
    thread->name[sizeof(thread->name) - 1] = '\0';
}

void furi_thread_set_stack_size(FuriThread *thread, size_t stack_size)
{
    thread->stack_size = stack_size;
}

void furi_thread_set_context(FuriThread *thread, void *context)
{
    thread->context = context;
}

void furi_thread_set_priority(FuriThread *thread, FuriThreadPriority priority)
{
    /* Clamp to the RTOS range; Furi's Highest maps below timer/ISR daemons. */
    UBaseType_t p = (UBaseType_t)priority;
    if (p >= configMAX_PRIORITIES) {
        p = configMAX_PRIORITIES - 1;
    }
    thread->priority = p;
}

void furi_thread_set_callback(FuriThread *thread, FuriThreadCallback callback)
{
    thread->callback = callback;
}

void furi_thread_start(FuriThread *thread)
{
    /* Both Furi and ESP-IDF's xTaskCreate take the stack size in BYTES (ESP-IDF
     * differs from vanilla FreeRTOS here), so pass it straight through -- do NOT
     * divide by the word size, or the NFC worker gets a quarter of the 8 KB it
     * asks for and overflows deep in the poller. */
    BaseType_t ok = xTaskCreate(furi_thread_trampoline, thread->name[0] ? thread->name : "FuriThread",
        thread->stack_size, thread, thread->priority, &thread->task);
    furi_check(ok == pdPASS);
}

bool furi_thread_join(FuriThread *thread)
{
    /* The trampoline gives this right before vTaskDelete(NULL). */
    xSemaphoreTake(thread->joined, portMAX_DELAY);
    flags_release(thread->task);
    thread->task = NULL;
    return true;
}

/* --- mutex ---------------------------------------------------------------- */

struct FuriMutex {
    SemaphoreHandle_t sem;
    bool recursive;
};

FuriMutex *furi_mutex_alloc(FuriMutexType type)
{
    FuriMutex *m = malloc(sizeof(FuriMutex));
    if (m == NULL) {
        return NULL;
    }
    m->recursive = (type == FuriMutexTypeRecursive);
    m->sem = m->recursive ? xSemaphoreCreateRecursiveMutex() : xSemaphoreCreateMutex();
    if (m->sem == NULL) {
        free(m);
        return NULL;
    }
    return m;
}

void furi_mutex_free(FuriMutex *instance)
{
    if (instance == NULL) {
        return;
    }
    vSemaphoreDelete(instance->sem);
    free(instance);
}

FuriStatus furi_mutex_acquire(FuriMutex *instance, uint32_t timeout)
{
    if (instance == NULL) {
        return FuriStatusErrorParameter;
    }
    const TickType_t to = (timeout == FuriWaitForever) ? portMAX_DELAY : pdMS_TO_TICKS(timeout);
    BaseType_t ok =
        instance->recursive ? xSemaphoreTakeRecursive(instance->sem, to) : xSemaphoreTake(instance->sem, to);
    return (ok == pdTRUE) ? FuriStatusOk : FuriStatusErrorTimeout;
}

FuriStatus furi_mutex_release(FuriMutex *instance)
{
    if (instance == NULL) {
        return FuriStatusErrorParameter;
    }
    BaseType_t ok =
        instance->recursive ? xSemaphoreGiveRecursive(instance->sem) : xSemaphoreGive(instance->sem);
    return (ok == pdTRUE) ? FuriStatusOk : FuriStatusError;
}

FuriThreadId furi_mutex_get_owner(FuriMutex *instance)
{
    if (instance == NULL) {
        return NULL;
    }
    return (FuriThreadId)xSemaphoreGetMutexHolder(instance->sem);
}

/* --- random --------------------------------------------------------------- */

void furi_hal_random_fill_buf(uint8_t *buf, uint32_t len)
{
    esp_fill_random(buf, len);
}

uint32_t furi_hal_random_get(void)
{
    return esp_random();
}

/* THE ALLOCATOR THE VENDORED TREES ARE COMPILED AGAINST.
 *
 * On a Flipper, malloc returns ZEROED memory -- their memmgr promises it and
 * their code relies on it, which cost this port a crash when a decoder read an
 * uninitialised field (see docs/apps/SUBGHZ.md). Newlib makes no such promise,
 * so every vendored source is built with -Dmalloc pointing here. It lives in
 * flipper_core because both ports need the same promise, and because a macro
 * that redirects malloc must not resolve to a symbol in a component that
 * happens to be linked first.
 *
 * The -D also rewrites stdlib.h's own declaration of malloc, which is what
 * gives this function a prototype under GCC 14. Pairs with plain free(). */
void *flipper_core_alloc(size_t size)
{
    return calloc(1, size);
}
