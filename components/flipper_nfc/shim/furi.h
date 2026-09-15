/* Furi core, shimmed to ESP-IDF/FreeRTOS. See docs/FLIPPER-NFC-PORT.md.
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
void furi_crash_impl(const char* message);

#define furi_check(cond, ...)                              \
    do {                                                   \
        if(!(cond)) furi_crash_impl("furi_check: " #cond); \
    } while(0)

#define furi_assert(cond, ...)                              \
    do {                                                    \
        if(!(cond)) furi_crash_impl("furi_assert: " #cond); \
    } while(0)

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

/* --- kernel.h ------------------------------------------------------------- */
void furi_delay_ms(uint32_t ms);
void furi_delay_us(uint32_t us);
bool furi_kernel_is_irq_or_masked(void);

/* --- thread.h: flags are the NFC event system ----------------------------- */
typedef void* FuriThreadId;

FuriThreadId furi_thread_get_current_id(void);
uint32_t furi_thread_flags_set(FuriThreadId thread_id, uint32_t flags);
uint32_t furi_thread_flags_clear(uint32_t flags);
uint32_t furi_thread_flags_get(void);
uint32_t furi_thread_flags_wait(uint32_t flags, uint32_t options, uint32_t timeout);

/* --- mutex.h -------------------------------------------------------------- */
typedef enum {
    FuriMutexTypeNormal,
    FuriMutexTypeRecursive,
} FuriMutexType;

typedef struct FuriMutex FuriMutex;

FuriMutex* furi_mutex_alloc(FuriMutexType type);
void furi_mutex_free(FuriMutex* instance);
FuriStatus furi_mutex_acquire(FuriMutex* instance, uint32_t timeout);
FuriStatus furi_mutex_release(FuriMutex* instance);
FuriThreadId furi_mutex_get_owner(FuriMutex* instance);

#ifdef __cplusplus
}
#endif
