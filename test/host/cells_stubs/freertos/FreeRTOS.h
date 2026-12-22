/* What the Cell Scanner's receiver asks of FreeRTOS: the test drives it on
 * one thread, on a clock of its own (test_cells.c). */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef void *SemaphoreHandle_t;
#define portMAX_DELAY     0xffffffffu
#define pdPASS            1
#define pdMS_TO_TICKS(ms) (ms)
void vTaskDelay(uint32_t ticks);
#define vTaskDelete(t)                              ((void)(t))
#define xTaskCreatePinnedToCore(f, n, s, a, p, h, c) ((void)(f), pdPASS)
#define xSemaphoreCreateMutex()                     ((void *)1)
#define xSemaphoreCreateBinary()                    ((void *)1)
#define xSemaphoreTake(s, t)                        ((void)(s))
#define xSemaphoreGive(s)                           ((void)(s))
#define vSemaphoreDelete(s)                         ((void)(s))
