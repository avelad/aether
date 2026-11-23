#pragma once
#include "../../../../sim/shims/freertos/FreeRTOS.h"
#include <mutex>
typedef std::mutex portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED \
    {                                \
    }
#define portENTER_CRITICAL(mux) ((mux)->lock())
#define portEXIT_CRITICAL(mux)  ((mux)->unlock())
