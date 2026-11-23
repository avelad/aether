#include "os_front_led.h"

#if OS_FRONT_LED_SUPPORTED
#include "os_front_led_policy.h"
#include "board.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <stdatomic.h>

static atomic_bool s_pending;
static atomic_uint s_generation;
static atomic_bool s_screen_on = true;
static SemaphoreHandle_t s_changed;

void os_front_led_pending(bool pending)
{
    const bool was = atomic_exchange(&s_pending, pending);
    if (!was && pending) {
        atomic_fetch_add(&s_generation, 1);
    }
    if (was != pending && s_changed) {
        xSemaphoreGive(s_changed);
    }
}

void os_front_led_set_screen_on(bool on)
{
    atomic_store(&s_screen_on, on);
}
bool os_front_led_screen_is_on(void)
{
    return atomic_load(&s_screen_on);
}

static void led_task(void *arg)
{
    (void)arg;
    os_front_led_policy_t policy = {0};
    unsigned generation = 0;
    int written = -1;
    while (board_front_led_available()) {
        /* Acknowledge + new arrival can coalesce into one semaphore wake.
         * Keep that new cycle distinct even if the worker missed the off state. */
        const unsigned next = atomic_load(&s_generation);
        if (next != generation) {
            policy.active = false;
            generation = next;
        }
        uint32_t wait_ms;
        const bool on = os_front_led_policy_step(
            &policy, atomic_load(&s_pending), (uint32_t)(esp_timer_get_time() / 1000), &wait_ms);
        if (written != (int)on) {
            if (board_front_led_set(on)) {
                written = on;
            } else {
                written = -1;
                wait_ms = 1000;  /* Failed bus: retry without a tight loop. */
            }
        }
        /* Also notice shutdown while idle. All bus access stays on this
         * priority-2 worker, including a failed transaction's timeout. */
        if (!wait_ms || wait_ms > 1000) {
            wait_ms = 1000;
        }
        TickType_t ticks = pdMS_TO_TICKS(wait_ms);
        xSemaphoreTake(s_changed, ticks ? ticks : 1);
    }
    vTaskDelete(NULL);
}

void os_front_led_init(void)
{
    if (s_changed || !board_front_led_available()) {
        return;
    }
    /* The reference driver initializes the output high. Establish our own
     * idle state before any notification can arrive. */
    board_front_led_set(false);
    s_changed = xSemaphoreCreateBinary();
    if (!s_changed) {
        return;
    }
    if (xTaskCreate(led_task, "front_led", 3072, NULL, 2, NULL) != pdPASS) {
        ESP_LOGE("front_led", "worker would not start");
    }
}
#endif
