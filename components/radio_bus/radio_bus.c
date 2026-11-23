#include "radio_bus.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static StaticSemaphore_t s_buf;
static SemaphoreHandle_t s_lock;
static portMUX_TYPE s_init = portMUX_INITIALIZER_UNLOCKED;

static SemaphoreHandle_t bus_lock(void)
{
    /* Created on first use, from whichever task gets here first: the static
     * constructor needs no allocation, so it is safe inside the critical
     * section that stops two tasks creating it at once. */
    if (!s_lock) {
        portENTER_CRITICAL(&s_init);
        if (!s_lock) {
            s_lock = xSemaphoreCreateRecursiveMutexStatic(&s_buf);
        }
        portEXIT_CRITICAL(&s_init);
    }
    return s_lock;
}

void radio_bus_lock(void)
{
    xSemaphoreTakeRecursive(bus_lock(), portMAX_DELAY);
}
void radio_bus_unlock(void)
{
    xSemaphoreGiveRecursive(bus_lock());
}
