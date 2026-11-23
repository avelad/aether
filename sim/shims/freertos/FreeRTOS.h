/* Just enough FreeRTOS to run the OS on a laptop: nine functions, over
 * pthreads. One tick is one millisecond here, which is not the device's rate --
 * it does not matter because nothing in this codebase reasons about ticks
 * except through pdMS_TO_TICKS. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define pdTRUE  1
#define pdFALSE 0
#define pdPASS  1
#define pdFAIL  0

#define configTICK_RATE_HZ 1000
typedef uint32_t TickType_t;
#define portMAX_DELAY      ((TickType_t)0xFFFFFFFFu)
#define pdMS_TO_TICKS(ms)  ((TickType_t)(ms))
#define portTICK_PERIOD_MS 1
#define tskIDLE_PRIORITY   0
