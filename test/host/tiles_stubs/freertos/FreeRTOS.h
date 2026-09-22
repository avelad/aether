/* Just enough FreeRTOS for svc_tiles.c to compile on the host. The queue is
 * pure arithmetic under a mutex; the test never starts a worker, so the
 * scheduler side of this is types and no-ops. */
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef uint32_t TickType_t;
#define portMAX_DELAY     ((TickType_t)0xFFFFFFFFu)
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
#define pdTRUE            1
#define pdFALSE           0
#define pdPASS            1
