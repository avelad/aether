/* Simulator seam: real codecs, files and service; only the physical RMT is fake.
 * Frames arrive only when a harness injects one, never by a UI timer. */
#include "board_infrared.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <stdatomic.h>
#include <stdlib.h>
#include "os_i18n.h"
#include "app_infrared_i18n_T.inc"
static SemaphoreHandle_t lock;
static ir_signal_t injected;
static bool listening;
static atomic_uint sent;
static atomic_uint transmit_delay = 2;
static atomic_bool receive_failure;
bool board_ir_init(void)
{
    if (!lock) {
        lock = xSemaphoreCreateMutex();
    }
    return lock != NULL;
}
void board_ir_deinit(void)
{
    listening = false;
    if (lock) {
        xSemaphoreTake(lock, portMAX_DELAY);
        ir_signal_clear(&injected);
        xSemaphoreGive(lock);
    }
}
bool board_ir_receive_start(void)
{
    if (!board_ir_init()) {
        return false;
    }
    listening = true;
    return true;
}
void board_ir_receive_stop(void)
{
    listening = false;
}
int board_ir_receive_poll(ir_signal_t *signal)
{
    if (listening && atomic_exchange(&receive_failure, false)) {
        return -1;
    }
    if (!listening || xSemaphoreTake(lock, 0) != pdTRUE) {
        return 0;
    }
    bool ready = injected.count > 0;
    if (ready) {
        ir_signal_clear(signal);
        *signal = injected;
        injected = (ir_signal_t){0};
    }
    xSemaphoreGive(lock);
    return ready ? 1 : 0;
}
bool board_ir_transmit(const ir_signal_t *signal, bool (*cancelled)(void *), void *context)
{
    uint32_t *timings;
    size_t count;
    if (!ir_encode_signal(signal, &timings, &count)) {
        return false;
    }
    size_t words = ir_rmt_word_count(timings, count);
    uint32_t *packed = calloc(words, sizeof(*packed));
    bool valid = packed && ir_rmt_pack(timings, count, packed, words);
    free(packed);
    free(timings);
    vTaskDelay(pdMS_TO_TICKS(atomic_load(&transmit_delay)));
    if (!valid || (cancelled && cancelled(context))) {
        return false;
    }
    atomic_fetch_add(&sent, 1);
    return true;
}
void infrared_sim_inject(const uint32_t *timings, size_t count)
{
    board_ir_init();
    xSemaphoreTake(lock, portMAX_DELAY);
    ir_signal_t frame = {
        .raw = true, .frequency = 38000, .duty_cycle = .33f, .timings = (uint32_t *)timings, .count = count};
    ir_signal_copy(&injected, &frame);
    xSemaphoreGive(lock);
}
unsigned infrared_sim_sent(void)
{
    return atomic_load(&sent);
}
void infrared_sim_tx_delay(unsigned ms)
{
    atomic_store(&transmit_delay, ms);
}
void infrared_sim_fail_rx(void)
{
    atomic_store(&receive_failure, true);
}
size_t infrared_sim_string_count(void)
{
    return T_COUNT;
}
const char *infrared_sim_string(size_t language, size_t index)
{
    return T_STR[language][index];
}
