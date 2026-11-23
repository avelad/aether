#pragma once
#include "FreeRTOS.h"
#include <stddef.h>
void vTaskDelay(unsigned ticks);
UBaseType_t uxTaskPriorityGet(void *task);
void vTaskPrioritySet(void *task, UBaseType_t priority);
