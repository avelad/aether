#pragma once
#include <stdint.h>

#include "FreeRTOS.h"

typedef struct sim_sem *SemaphoreHandle_t;

SemaphoreHandle_t xSemaphoreCreateMutex(void);
SemaphoreHandle_t xSemaphoreCreateRecursiveMutex(void);
SemaphoreHandle_t xSemaphoreCreateBinary(void);
/* A binary semaphore is this one with a ceiling of 1, which is how it is
 * implemented. svc_tiles wants the counting kind: one give per queued tile,
 * several workers taking. */
SemaphoreHandle_t xSemaphoreCreateCounting(uint32_t max, uint32_t initial);
void vSemaphoreDelete(SemaphoreHandle_t s);
int xSemaphoreTake(SemaphoreHandle_t s, TickType_t wait);
int xSemaphoreGive(SemaphoreHandle_t s);
int xSemaphoreTakeRecursive(SemaphoreHandle_t s, TickType_t wait);
int xSemaphoreGiveRecursive(SemaphoreHandle_t s);
