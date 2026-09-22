#pragma once
#include "FreeRTOS.h"

typedef struct stub_sem *SemaphoreHandle_t;

SemaphoreHandle_t xSemaphoreCreateMutex(void);
SemaphoreHandle_t xSemaphoreCreateCounting(uint32_t max, uint32_t initial);
int xSemaphoreTake(SemaphoreHandle_t s, TickType_t wait);
int xSemaphoreGive(SemaphoreHandle_t s);

/* How many gives the counting semaphore has taken, so a test can assert that a
 * queue insert woke a worker and an eviction did not. */
int stub_sem_count(SemaphoreHandle_t s);
