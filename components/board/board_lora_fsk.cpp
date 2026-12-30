/* board_lora_fsk.h has the contract.
 *
 * THE SLICER HAS A TASK OF ITS OWN, on core 0. In the stream's sink, on core 1
 * between two reads of a FIFO that fills in 2 ms, it cost the stream 66 cuts in
 * a minute (V1). The sink copies into a ring and leaves. */
#include "board_lora_fsk.h"

#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "fsk_slicer.h"

static const char *TAG = "lora_fsk";

static constexpr uint8_t kGain = 10;
static constexpr uint32_t kRssiPeriodUs = 2000;
static constexpr uint32_t kRing = 65536; /* bytes, a power of two: 131 ms */
static constexpr uint32_t kChunk = 512;

EXT_RAM_BSS_ATTR static int8_t s_ring[kRing];
/* Bytes since the start: the sink's, the task's, and where the stream last
 * began again. Written by one side each, behind the samples they count. */
static uint32_t s_head, s_tail, s_cut;
static volatile uint32_t s_dropped;

static fsk_slicer_t s_slicer;
static TaskHandle_t volatile s_task;
static volatile bool s_on, s_stop;
static uint32_t s_runs;
static board_lora_run_sink s_sink;
static void *s_ctx;

static void on_run(int32_t run_us, void *)
{
    s_runs++;
    s_sink(run_us, s_ctx);
}

static void on_iq(const int8_t *iq, size_t bytes, uint32_t, bool first, void *)
{
    const uint32_t head = s_head;
    const uint32_t n = (uint32_t)bytes & ~1u;
    if (head - __atomic_load_n(&s_tail, __ATOMIC_ACQUIRE) + n > kRing) {
        s_dropped = s_dropped + 1;
        __atomic_store_n(&s_cut, head, __ATOMIC_RELEASE);
        return;
    }
    if (first) {
        __atomic_store_n(&s_cut, head, __ATOMIC_RELEASE);
    }
    const uint32_t at = head % kRing;
    const uint32_t one = n < kRing - at ? n : kRing - at;
    memcpy(s_ring + at, iq, one);
    memcpy(s_ring, iq + one, n - one);
    __atomic_store_n(&s_head, head + n, __ATOMIC_RELEASE);
    if (s_task) {
        xTaskNotifyGive(s_task);
    }
}

static void slice_task(void *)
{
    uint32_t cut = 0;
    while (!s_stop) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(20));
        for (;;) {
            const uint32_t tail = s_tail;
            uint32_t n = __atomic_load_n(&s_head, __ATOMIC_ACQUIRE) - tail;
            const uint32_t to_cut = __atomic_load_n(&s_cut, __ATOMIC_ACQUIRE);
            if (to_cut != cut && to_cut == tail) {
                fsk_slicer_restart(&s_slicer);
                cut = to_cut;
            } else if (to_cut != cut && to_cut - tail < n) {
                n = to_cut - tail; /* up to the break first */
            }
            if (n == 0 || s_stop) {
                break;
            }
            const uint32_t at = tail % kRing;
            n = n < kChunk ? n : kChunk;
            n = n < kRing - at ? n : kRing - at;
            fsk_slicer_feed(&s_slicer, s_ring + at, n / 2u);
            __atomic_store_n(&s_tail, tail + n, __ATOMIC_RELEASE);
        }
    }
    s_task = nullptr;
    vTaskDeleteWithCaps(nullptr);
}

static void slice_stop(void)
{
    s_stop = true;
    for (int i = 0; i < 100 && s_task; i++) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

bool board_lora_fsk_rx_holds(board_iq_sink sink)
{
    return s_on && sink != on_iq;
}

bool board_lora_fsk_rx_start(uint32_t frequency_hz, uint32_t deviation_hz, board_lora_run_sink sink, void *ctx)
{
    /* board_iq_start() ends whatever streams: not from here. */
    if (s_on || s_task || board_iq_state() != BOARD_IQ_OFF || !sink || !deviation_hz) {
        return false;
    }
    s_sink = sink;
    s_ctx = ctx;
    s_runs = 0;
    s_head = 0;
    s_tail = 0;
    s_cut = 0;
    s_dropped = 0;
    s_stop = false;
    fsk_slicer_init(&s_slicer, deviation_hz, on_run, nullptr);
    /* The stack out of LP RAM, as the stream's (board_lora_iq.cpp). */
    TaskHandle_t task = nullptr;
    if (xTaskCreatePinnedToCoreWithCaps(
            slice_task, "lora_fsks", 4096, nullptr, 7, &task, 0, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) != pdPASS &&
        xTaskCreatePinnedToCoreWithCaps(slice_task, "lora_fsks", 4096, nullptr, 7, &task, 0, MALLOC_CAP_SPIRAM) !=
            pdPASS) {
        return false;
    }
    s_task = task;
    if (!board_iq_start(frequency_hz, kGain, on_iq, nullptr)) {
        slice_stop();
        return false;
    }
    board_iq_rssi_period(kRssiPeriodUs);
    s_on = true;
    ESP_LOGI(TAG, "receiving at %lu Hz, +/-%lu Hz", (unsigned long)frequency_hz, (unsigned long)deviation_hz);
    return true;
}

void board_lora_fsk_rx_stop(void)
{
    if (!s_on) {
        return;
    }
    const uint32_t cuts = board_iq_restarts();
    board_iq_stop();
    slice_stop();
    s_on = false;
    ESP_LOGI(TAG, "stopped: %lu runs, the stream cut %lu times, %lu blocks dropped", (unsigned long)s_runs,
        (unsigned long)cuts, (unsigned long)s_dropped);
}

bool board_lora_fsk_rx_running(void)
{
    return s_on && board_iq_state() != BOARD_IQ_FAILED && board_iq_state() != BOARD_IQ_OFF;
}

float board_lora_fsk_rx_rssi(void)
{
    return s_on ? board_iq_rssi() : -127.0f;
}
