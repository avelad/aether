/* RMT pin, polarity, clock and carrier configuration follow LILYGO's complete
 * lilygobox-espidf t_display_p4_air/infrared.cpp.
 * The demodulator supplies an active-low envelope; TX is active-high.
 * Only the service worker owns these channels. ISR publishes completion only. */
#include "board_infrared.h"
#include "lilygo_device_driver.h"
#include "driver/gpio.h"
#include "driver/rmt_rx.h"
#include "driver/rmt_tx.h"
#include "driver/rmt_encoder.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include <atomic>
#include <stdlib.h>
#include <string.h>

namespace pins = lilygo_device_driver::t_display_p4_air::gpio::infrared;
static_assert(pins::kTx == 28 && pins::kRx == 29, "AIR infrared pin mapping changed");
static_assert(CONFIG_XTAL_FREQ == 40, "AIR infrared clock dividers require a 40 MHz crystal");
static rmt_channel_handle_t rx, tx;
static rmt_encoder_handle_t encoder;
static rmt_symbol_word_t *received;
static std::atomic<size_t> received_count;
static std::atomic<bool> ready;
static bool receiving;
static constexpr size_t RX_SYMBOLS = IR_TIMINGS_MAX / 2;
static constexpr uint32_t RX_TICK_US = 8;

static bool IRAM_ATTR receive_done(rmt_channel_handle_t, const rmt_rx_done_event_data_t *event, void *)
{
    received_count.store(event->num_symbols, std::memory_order_relaxed);
    ready.store(true, std::memory_order_release);
    return false;
}
static void cleanup(void)
{
    if (rx) {
        rmt_disable(rx);
        rmt_del_channel(rx);
        rx = nullptr;
    }
    if (tx) {
        rmt_disable(tx);
        rmt_del_channel(tx);
        tx = nullptr;
    }
    if (encoder) {
        rmt_del_encoder(encoder);
        encoder = nullptr;
    }
    free(received);
    received = nullptr;
    receiving = false;
    ready.store(false);
}
void board_ir_deinit(void)
{
    cleanup();
}
bool board_ir_init(void)
{
    if (rx && tx) {
        return true;
    }
    received = (rmt_symbol_word_t *)heap_caps_aligned_calloc(
        64, RX_SYMBOLS, sizeof(*received), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!received) {
        return false;
    }
    rmt_rx_channel_config_t rc = {};
    rc.gpio_num = (gpio_num_t)pins::kRx;
    /* IDF picks the first group divider that fits the channel's 8-bit divider.
     * RX first on the 40 MHz crystal gives an exact 20 MHz group, then exact
     * 125 kHz RX and 1 MHz TX. Default PLL80M would choose 80/3 MHz instead. */
    rc.clk_src = RMT_CLK_SRC_XTAL;
    rc.resolution_hz = 1000000 / RX_TICK_US;
    rc.mem_block_symbols = RX_SYMBOLS;
    rc.flags.with_dma = true;
    if (rmt_new_rx_channel(&rc, &rx) != ESP_OK) {
        cleanup();
        return false;
    }
    rmt_rx_event_callbacks_t cb = {};
    cb.on_recv_done = receive_done;
    if (rmt_rx_register_event_callbacks(rx, &cb, nullptr) != ESP_OK) {
        cleanup();
        return false;
    }
    rmt_tx_channel_config_t tc = {};
    tc.gpio_num = (gpio_num_t)pins::kTx;
    tc.clk_src = RMT_CLK_SRC_XTAL;
    tc.resolution_hz = 1000000;
    tc.mem_block_symbols = 48;
    tc.trans_queue_depth = 1;
    rmt_copy_encoder_config_t ec = {};
    if (rmt_new_tx_channel(&tc, &tx) != ESP_OK || rmt_new_copy_encoder(&ec, &encoder) != ESP_OK ||
        rmt_enable(tx) != ESP_OK) {
        cleanup();
        return false;
    }
    return true;
}
bool board_ir_receive_start(void)
{
    if (!board_ir_init()) {
        return false;
    }
    if (!receiving && rmt_enable(rx) != ESP_OK) {
        return false;
    }
    receiving = true;
    ready.store(false);
    rmt_receive_config_t config = {};
    config.signal_range_min_ns = 1000;
    /* An 8 us RX tick fits Flipper's 150 ms RAW frame boundary in the 15-bit
     * duration field. A 1 us tick would split AC frames at only 32.767 ms. */
    config.signal_range_max_ns = 150000000;
    if (rmt_receive(rx, received, RX_SYMBOLS * sizeof(*received), &config) != ESP_OK) {
        board_ir_receive_stop();
        return false;
    }
    return true;
}
void board_ir_receive_stop(void)
{
    if (receiving) {
        rmt_disable(rx);
    }
    receiving = false;
    ready.store(false);
}
int board_ir_receive_poll(ir_signal_t *out)
{
    if (!receiving || !ready.load(std::memory_order_acquire)) {
        return 0;
    }
    size_t symbols = received_count.load();
    if (symbols >= RX_SYMBOLS) {
        board_ir_receive_stop();
        return -1;
    }
    ir_signal_t signal = {};
    signal.raw = true;
    signal.frequency = 38000;
    signal.duty_cycle = .33f;
    signal.timings = (uint32_t *)heap_caps_malloc(IR_TIMINGS_MAX * sizeof(uint32_t), MALLOC_CAP_SPIRAM);
    if (!signal.timings) {
        board_ir_receive_stop();
        return -1;
    }
    bool last_mark = false;
    for (size_t i = 0; i < symbols; i++) {
        for (int half = 0; half < 2; half++) {
            uint32_t duration = (half ? received[i].duration1 : received[i].duration0) * RX_TICK_US;
            bool mark = !(half ? received[i].level1 : received[i].level0);
            if (!duration || (!signal.count && !mark)) {
                continue;
            }
            if (signal.count && mark == last_mark) {
                signal.timings[signal.count - 1] += duration;
            } else {
                signal.timings[signal.count++] = duration;
                last_mark = mark;
            }
        }
    }
    /* The final timeout space is synthetic; it is not part of the waveform. */
    if (signal.count && !(signal.count & 1)) {
        signal.count--;
    }
    ready.store(false);
    if (!signal.count) {
        ir_signal_clear(&signal);
        return board_ir_receive_start() ? 0 : -1;
    }
    ir_signal_clear(out);
    *out = signal;
    return board_ir_receive_start() ? 1 : -1;
}
bool board_ir_transmit(const ir_signal_t *signal, bool (*cancelled)(void *), void *context)
{
    if (!board_ir_init()) {
        return false;
    }
    board_ir_receive_stop();
    uint32_t *timings = nullptr;
    size_t count = 0;
    if (!ir_encode_signal(signal, &timings, &count)) {
        return false;
    }
    uint64_t total = 0;
    for (size_t i = 0; i < count; i++) {
        total += timings[i];
    }
    size_t words = ir_rmt_word_count(timings, count);
    if (!words) {
        free(timings);
        return false;
    }
    /* Splitting a long space preserves its level rather than truncating 15-bit
     * durations or toggling the carrier between chunks. */
    static_assert(sizeof(rmt_symbol_word_t) == sizeof(uint32_t), "RMT word ABI changed");
    auto *symbols =
        (uint32_t *)heap_caps_calloc(words, sizeof(uint32_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!symbols) {
        free(timings);
        return false;
    }
    ir_rmt_pack(timings, count, symbols, words);
    free(timings);
    rmt_carrier_config_t carrier = {};
    carrier.frequency_hz =
        signal->raw ? signal->frequency : infrared_get_protocol_frequency(signal->message.protocol);
    carrier.duty_cycle =
        signal->raw ? signal->duty_cycle : infrared_get_protocol_duty_cycle(signal->message.protocol);
    rmt_transmit_config_t config = {};
    config.flags.eot_level = 0;
    bool ok = rmt_apply_carrier(tx, &carrier) == ESP_OK &&
              rmt_transmit(tx, encoder, symbols, words * sizeof(*symbols), &config) == ESP_OK;
    if (ok) {
        int64_t deadline = esp_timer_get_time() + (int64_t)total + 1000000;
        while (true) {
            esp_err_t result = rmt_tx_wait_all_done(tx, 20);
            if (result == ESP_OK) {
                break;
            }
            if (result != ESP_ERR_TIMEOUT || esp_timer_get_time() > deadline ||
                (cancelled && cancelled(context))) {
                rmt_disable(tx);
                gpio_set_level((gpio_num_t)pins::kTx, 0);
                rmt_enable(tx);
                ok = false;
                break;
            }
        }
    }
    free(symbols);
    return ok;
}
