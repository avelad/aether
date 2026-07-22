#pragma once
#include "FreeRTOS.h"

typedef struct sim_sem *SemaphoreHandle_t;

SemaphoreHandle_t xSemaphoreCreateMutex(void);
SemaphoreHandle_t xSemaphoreCreateRecursiveMutex(void);
SemaphoreHandle_t xSemaphoreCreateBinary(void);
int xSemaphoreTake(SemaphoreHandle_t s, TickType_t wait);
int xSemaphoreGive(SemaphoreHandle_t s);
int xSemaphoreTakeRecursive(SemaphoreHandle_t s, TickType_t wait);
int xSemaphoreGiveRecursive(SemaphoreHandle_t s);
