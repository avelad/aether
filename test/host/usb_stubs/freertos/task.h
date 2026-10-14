#pragma once
#include "FreeRTOS.h"
int xTaskCreate(TaskFunction_t, const char *, uint32_t, void *, uint32_t, TaskHandle_t *);
void vTaskDelete(TaskHandle_t);
void vTaskDelay(TickType_t);
int xTaskNotifyWait(uint32_t, uint32_t, uint32_t *, TickType_t);
int xTaskNotify(TaskHandle_t, uint32_t, int);
