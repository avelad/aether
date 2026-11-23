/* Furi core, shimmed to ESP-IDF/FreeRTOS. See docs/apps/NFC.md.
 *
 * The concurrency surface the NFC stack uses: thread flags (its event system),
 * mutexes, delays and random. Thread flags map to a FreeRTOS EventGroup -- the
 * NFC event system has a single consumer thread, so one group carries the IRQ /
 * timer / abort flags the ISR and timers raise and the poller waits on. Strings,
 * queues and the record store come in with later layers. */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#include "furi_hal_gpio.h"
#include "furi_hal_spi.h"
#include "furi_string.h"
#ifndef FURI_PACKED
#define FURI_PACKED __attribute__((packed))
#endif
#ifndef _ATTRIBUTE
#define _ATTRIBUTE(x) __attribute__(x)
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* --- base.h: statuses, flag options, waits (values match upstream) -------- */
typedef enum {
    FuriWaitForever = 0xFFFFFFFFU,
} FuriWait;

typedef enum {
    FuriFlagWaitAny = 0x00000000U,
    FuriFlagWaitAll = 0x00000001U,
    FuriFlagNoClear = 0x00000002U,
    FuriFlagError = 0x80000000U,
    FuriFlagErrorUnknown = 0xFFFFFFFFU,
    FuriFlagErrorTimeout = 0xFFFFFFFEU,
    FuriFlagErrorResource = 0xFFFFFFFDU,
    FuriFlagErrorParameter = 0xFFFFFFFCU,
    FuriFlagErrorISR = 0xFFFFFFFAU,
} FuriFlag;

typedef enum {
    FuriStatusOk = 0,
    FuriStatusError = -1,
    FuriStatusErrorTimeout = -2,
    FuriStatusErrorResource = -3,
    FuriStatusErrorParameter = -4,
    FuriStatusErrorNoMemory = -5,
    FuriStatusErrorISR = -6,
    FuriStatusReserved = 0x7FFFFFFF,
} FuriStatus;

/* --- check.h: assertions -------------------------------------------------- */
void furi_crash_impl(const char *message);

#define furi_check(cond, ...)                      \
    do {                                           \
        if (!(cond))                               \
            furi_crash_impl("furi_check: " #cond); \
    } while (0)

#define furi_assert(cond, ...)                      \
    do {                                            \
        if (!(cond))                                \
            furi_crash_impl("furi_assert: " #cond); \
    } while (0)

#define furi_crash(...) furi_crash_impl("furi_crash")

/* --- log.h: map to the ESP console ---------------------------------------- */
#include "esp_log.h"
#define FURI_LOG_E(tag, ...) ESP_LOGE(tag, __VA_ARGS__)
#define FURI_LOG_W(tag, ...) ESP_LOGW(tag, __VA_ARGS__)
#define FURI_LOG_I(tag, ...) ESP_LOGI(tag, __VA_ARGS__)
#define FURI_LOG_D(tag, ...) ESP_LOGD(tag, __VA_ARGS__)
#define FURI_LOG_T(tag, ...) ESP_LOGV(tag, __VA_ARGS__)

#ifndef UNUSED
#define UNUSED(x) ((void)(x))
#endif

/* --- common_defs.h -------------------------------------------------------- */
#include <math.h> /* sqrtf/fabsf, used by the Classic nested statistics */

#ifndef COUNT_OF
#define COUNT_OF(x) (sizeof(x) / sizeof((x)[0]))
#endif

#define FURI_BIT(x, n)       (((x) >> (n)) & 1)
#define FURI_BIT_SET(x, n)   ((x) |= (1UL << (n)))
#define FURI_BIT_CLEAR(x, n) ((x) &= ~(1UL << (n)))
#define FURI_BIT_FLIP(x, n)  ((x) ^= (1UL << (n)))

#define FURI_SWAP(x, y)       \
    do {                      \
        typeof(x) SWAP = (x); \
        (x) = (y);            \
        (y) = SWAP;           \
    } while (0)

#ifndef MAX
#define MAX(a, b)               \
    ({                          \
        __typeof__(a) _a = (a); \
        __typeof__(b) _b = (b); \
        _a > _b ? _a : _b;      \
    })
#endif
#ifndef MIN
#define MIN(a, b)               \
    ({                          \
        __typeof__(a) _a = (a); \
        __typeof__(b) _b = (b); \
        _a < _b ? _a : _b;      \
    })
#endif

/* --- kernel.h ------------------------------------------------------------- */
void furi_delay_ms(uint32_t ms);
void furi_delay_us(uint32_t us);
bool furi_kernel_is_irq_or_masked(void);

/* --- thread.h ------------------------------------------------------------- */
/* Flags are the NFC event system, and they are PER THREAD: the sync poller API
 * signals completion from the worker thread to the calling thread while the
 * worker is itself waiting on furi_hal_nfc flags, and their bit values overlap
 * (MF_CLASSIC_POLLER_COMPLETE_EVENT == FuriHalNfcEventInternalTypeAbort). The
 * impl keeps one FreeRTOS EventGroup per task (see flipper_furi.c). */
typedef void *FuriThreadId;

FuriThreadId furi_thread_get_current_id(void);
uint32_t furi_thread_flags_set(FuriThreadId thread_id, uint32_t flags);
uint32_t furi_thread_flags_clear(uint32_t flags);
uint32_t furi_thread_flags_get(void);
uint32_t furi_thread_flags_wait(uint32_t flags, uint32_t options, uint32_t timeout);

/* The worker thread the Nfc instance runs its poller/listener loop on. */
typedef struct FuriThread FuriThread;
typedef int32_t (*FuriThreadCallback)(void *context);

typedef enum {
    FuriThreadPriorityIdle = 1,
    FuriThreadPriorityLowest = 14,
    FuriThreadPriorityLow = 15,
    FuriThreadPriorityNormal = 16,
    FuriThreadPriorityHigh = 17,
    FuriThreadPriorityHighest = 18,
    FuriThreadPriorityIsr = 32,
} FuriThreadPriority;

FuriThread *furi_thread_alloc(void);
void furi_thread_free(FuriThread *thread);
void furi_thread_set_name(FuriThread *thread, const char *name);
void furi_thread_set_stack_size(FuriThread *thread, size_t stack_size);
void furi_thread_set_context(FuriThread *thread, void *context);
void furi_thread_set_priority(FuriThread *thread, FuriThreadPriority priority);
void furi_thread_set_callback(FuriThread *thread, FuriThreadCallback callback);
void furi_thread_start(FuriThread *thread);
bool furi_thread_join(FuriThread *thread);

/* --- record.h: only the storage record is referenced, and only on the never-
 * taken nested-attack path; the stub in flipper_furi_stubs.c satisfies it. --- */
void *furi_record_open(const char *name);
void furi_record_close(const char *name);

/* --- mutex.h -------------------------------------------------------------- */
typedef enum {
    FuriMutexTypeNormal,
    FuriMutexTypeRecursive,
} FuriMutexType;

typedef struct FuriMutex FuriMutex;

FuriMutex *furi_mutex_alloc(FuriMutexType type);
void furi_mutex_free(FuriMutex *instance);
FuriStatus furi_mutex_acquire(FuriMutex *instance, uint32_t timeout);
FuriStatus furi_mutex_release(FuriMutex *instance);
FuriThreadId furi_mutex_get_owner(FuriMutex *instance);

#ifdef __cplusplus
}
#endif
