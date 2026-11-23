#pragma once
#include <cstdint>
using TickType_t = unsigned;
using TaskHandle_t = void *;
using TaskFunction_t = void (*)(void *);
#define pdMS_TO_TICKS(x)       (x)
#define pdPASS                 1
#define portMAX_DELAY          UINT32_MAX
#define eSetValueWithOverwrite 0
