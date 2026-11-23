/* The timing engine: what Flipper does with TIM2 on an STM32, done with RMT on
 * the ESP32-P4. See docs/apps/SUBGHZ.md.
 *
 * Sub-GHz remotes send bare OOK pulse trains -- no sync word, no CRC, no length
 * byte -- so the CC1101 runs in asynchronous serial mode, where GDO0 carries the
 * raw demodulator output and the timing IS the data. Upstream captures both
 * edges with a timer in reset-slave mode and hands the decoders
 * (level, duration). RMT's native unit, rmt_symbol_word_t, IS a pair of
 * (level, duration) runs, so the conversion is a struct field read.
 *
 * THREE THINGS THE P4 MAKES US DESIGN FOR, none of which the STM32 has:
 *
 * 1. FIFTEEN BITS PER DURATION. RMT_LL_MAX_IDLE_VALUE is 32767 and the symbol's
 *    duration field is the same width, so at 1 us per tick no single level can
 *    exceed 32.767 ms. The idle threshold sits just under that (RX_IDLE_US) and
 *    the silence that ENDS a transmission is therefore never measured -- it is
 *    synthesised, once, as RX_GAP_US, which is what the decoders' "long gap"
 *    tests want. Dropping it instead would glue two presses of a remote into
 *    one unparsable parcel.
 * 2. RECEPTION IS A TRANSACTION, not a free-running timer. en_partial_rx keeps
 *    one transaction streaming while the buffer fills; when the hardware calls
 *    it last (idle), we re-arm from the ISR. The stream must not have a hole in
 *    it, so re-arming is the first thing the ISR does.
 * 3. THE DRAIN IS A TASK. The ISR only copies symbols into a FreeRTOS stream
 *    buffer; every decoder runs on the worker (flipper_subghz_rx.c), never here.
 */
#include "flipper_subghz_rmt.h"

#include <string.h>

#include "driver/rmt_rx.h"
#include "driver/rmt_tx.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"

static const char *TAG = "subghz_rmt";

/* 1 us per tick, exactly what upstream's prescaler gives, so every timing
 * constant in the vendored protocols means what it says. */
#define RMT_RESOLUTION_HZ 1000000U
/* Glitch filter. The CC1101's own data slicer is what cleans the signal; this
 * only rejects impossible edges. Capped by the hardware at 255 source-clock
 * ticks, so keep it small. */
#define RX_FILTER_NS 1000U
/* Idle threshold: a level held longer than this ends the transaction. Just
 * under the 32.767 ms the 15-bit field can hold. */
#define RX_IDLE_US 30000U
/* The synthesised silence handed to the decoders in its place. Longer than any
 * inter-frame gap a protocol defines, which is what makes it read as "reset". */
#define RX_GAP_US 300000U

/* One RMT memory block is 48 symbols; two gives the ping-pong room to breathe
 * without DMA, which nothing else on this board is competing for. */
#define RX_MEM_SYMBOLS 96
/* The transaction buffer the hardware fills; partial receives drain it. */
#define RX_BUF_SYMBOLS 256
/* Ring between the ISR and the worker, in symbols. A remote's whole parcel is a
 * few hundred edges, so this holds several without the worker having to be
 * prompt. */
#define RX_QUEUE_SYMBOLS 1024

static rmt_channel_handle_t s_rx_chan;
static rmt_channel_handle_t s_tx_chan;
static rmt_encoder_handle_t s_tx_encoder;
static rmt_symbol_word_t *s_rx_buf;
static StreamBufferHandle_t s_rx_queue;
static rmt_receive_config_t s_rx_cfg;
static volatile bool s_rx_running;
static volatile uint32_t s_rx_dropped;

/* --- RX ------------------------------------------------------------------- */

static bool IRAM_ATTR rx_done_isr(rmt_channel_handle_t chan, const rmt_rx_done_event_data_t *ed, void *ctx)
{
    (void)chan;
    (void)ctx;
    BaseType_t woken = pdFALSE;

    if (ed->num_symbols > 0) {
        const size_t bytes = ed->num_symbols * sizeof(rmt_symbol_word_t);
        if (xStreamBufferSendFromISR(s_rx_queue, ed->received_symbols, bytes, &woken) != bytes) {
            s_rx_dropped++;
        }
    }

    if (ed->flags.is_last && s_rx_running) {
        /* The transaction ended on an idle timeout: the carrier stopped. Mark
         * the gap so the decoders reset, then listen again. */
        rmt_symbol_word_t gap = {
            .level0 = 0,
            .duration0 = 0, /* 0 == "synthesised silence", expanded by the worker */
            .level1 = 0,
            .duration1 = 0,
        };
        xStreamBufferSendFromISR(s_rx_queue, &gap, sizeof(gap), &woken);
        rmt_receive(s_rx_chan, s_rx_buf, RX_BUF_SYMBOLS * sizeof(rmt_symbol_word_t), &s_rx_cfg);
    }

    return woken == pdTRUE;
}

bool flipper_subghz_rmt_rx_start(int gpio)
{
    if (s_rx_chan) {
        return true;
    }

    s_rx_buf =
        heap_caps_malloc(RX_BUF_SYMBOLS * sizeof(rmt_symbol_word_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    s_rx_queue = xStreamBufferCreate(RX_QUEUE_SYMBOLS * sizeof(rmt_symbol_word_t), sizeof(rmt_symbol_word_t));
    if (!s_rx_buf || !s_rx_queue) {
        ESP_LOGE(TAG, "rx alloc failed");
        flipper_subghz_rmt_rx_stop();
        return false;
    }

    rmt_rx_channel_config_t cfg = {
        .gpio_num = gpio,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = RMT_RESOLUTION_HZ,
        .mem_block_symbols = RX_MEM_SYMBOLS,
        .intr_priority = 0,
        .flags = {.invert_in = false, .with_dma = false, .io_loop_back = false},
    };
    if (rmt_new_rx_channel(&cfg, &s_rx_chan) != ESP_OK) {
        ESP_LOGE(TAG, "rmt_new_rx_channel failed");
        flipper_subghz_rmt_rx_stop();
        return false;
    }

    rmt_rx_event_callbacks_t cbs = {.on_recv_done = rx_done_isr};
    rmt_rx_register_event_callbacks(s_rx_chan, &cbs, NULL);
    rmt_enable(s_rx_chan);

    s_rx_cfg.signal_range_min_ns = RX_FILTER_NS;
    s_rx_cfg.signal_range_max_ns = RX_IDLE_US * 1000U;
    s_rx_cfg.flags.en_partial_rx = true;

    s_rx_dropped = 0;
    s_rx_running = true;
    if (rmt_receive(s_rx_chan, s_rx_buf, RX_BUF_SYMBOLS * sizeof(rmt_symbol_word_t), &s_rx_cfg) != ESP_OK) {
        ESP_LOGE(TAG, "rmt_receive failed");
        flipper_subghz_rmt_rx_stop();
        return false;
    }
    return true;
}

void flipper_subghz_rmt_rx_stop(void)
{
    s_rx_running = false;
    if (s_rx_chan) {
        rmt_disable(s_rx_chan);
        rmt_del_channel(s_rx_chan);
        s_rx_chan = NULL;
    }
    if (s_rx_queue) {
        vStreamBufferDelete(s_rx_queue);
        s_rx_queue = NULL;
    }
    free(s_rx_buf);
    s_rx_buf = NULL;
}

size_t flipper_subghz_rmt_rx_read(rmt_symbol_word_t *out, size_t max, uint32_t timeout_ms)
{
    if (!s_rx_queue || max == 0) {
        return 0;
    }
    size_t bytes =
        xStreamBufferReceive(s_rx_queue, out, max * sizeof(rmt_symbol_word_t), pdMS_TO_TICKS(timeout_ms));
    return bytes / sizeof(rmt_symbol_word_t);
}

uint32_t flipper_subghz_rmt_rx_dropped(void)
{
    return s_rx_dropped;
}

uint32_t flipper_subghz_rmt_gap_us(void)
{
    return RX_GAP_US;
}

/* --- TX ------------------------------------------------------------------- */

/* The pulse list is the .sub RAW convention: a signed microsecond duration per
 * run, positive for a high level and negative for a low one. Two runs make one
 * RMT symbol, so the encoder walks them in pairs and pads an odd tail with a
 * low run of its own -- ending on a high level would leave the modulator keyed. */
typedef struct {
    const int32_t *pulses;
    size_t count;
} tx_payload_t;

static uint16_t tx_clamp(int32_t us)
{
    uint32_t d = (uint32_t)(us < 0 ? -us : us);
    if (d == 0) {
        d = 1;
    }
    if (d > 32767U) {
        d = 32767U; /* the 15-bit ceiling; see the header comment */
    }
    return (uint16_t)d;
}

static size_t tx_encode(const void *data, size_t data_size, size_t symbols_written, size_t symbols_free,
    rmt_symbol_word_t *symbols, bool *done, void *arg)
{
    (void)data_size;
    (void)arg;
    const tx_payload_t *p = (const tx_payload_t *)data;
    size_t pos = symbols_written * 2; /* two runs per symbol */
    size_t written = 0;

    while (written < symbols_free && pos < p->count) {
        int32_t a = p->pulses[pos];
        int32_t b = (pos + 1 < p->count) ? p->pulses[pos + 1] : -1000;
        symbols[written].level0 = a > 0 ? 1 : 0;
        symbols[written].duration0 = tx_clamp(a);
        symbols[written].level1 = b > 0 ? 1 : 0;
        symbols[written].duration1 = tx_clamp(b);
        written++;
        pos += 2;
    }
    if (pos >= p->count) {
        *done = true;
    }
    return written;
}

bool flipper_subghz_rmt_tx(int gpio, const int32_t *pulses, size_t count)
{
    if (!pulses || count == 0) {
        return false;
    }

    rmt_tx_channel_config_t cfg = {
        .gpio_num = gpio,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = RMT_RESOLUTION_HZ,
        .mem_block_symbols = RX_MEM_SYMBOLS,
        .trans_queue_depth = 2,
        .intr_priority = 0,
        .flags = {.invert_out = false, .with_dma = false, .io_od_mode = false},
    };
    if (rmt_new_tx_channel(&cfg, &s_tx_chan) != ESP_OK) {
        ESP_LOGE(TAG, "rmt_new_tx_channel failed");
        return false;
    }

    rmt_simple_encoder_config_t enc = {.callback = tx_encode, .arg = NULL, .min_chunk_size = 64};
    if (rmt_new_simple_encoder(&enc, &s_tx_encoder) != ESP_OK) {
        ESP_LOGE(TAG, "rmt_new_simple_encoder failed");
        rmt_del_channel(s_tx_chan);
        s_tx_chan = NULL;
        return false;
    }

    /* The line must rest low: a high idle level is a keyed transmitter. */
    rmt_transmit_config_t tx_cfg = {.loop_count = 0, .flags = {.eot_level = 0}};
    tx_payload_t payload = {.pulses = pulses, .count = count};

    bool ok = rmt_enable(s_tx_chan) == ESP_OK &&
              rmt_transmit(s_tx_chan, s_tx_encoder, &payload, sizeof(payload), &tx_cfg) == ESP_OK &&
              rmt_tx_wait_all_done(s_tx_chan, 5000) == ESP_OK;
    if (!ok) {
        ESP_LOGE(TAG, "transmit failed");
    }

    rmt_disable(s_tx_chan);
    rmt_del_encoder(s_tx_encoder);
    rmt_del_channel(s_tx_chan);
    s_tx_encoder = NULL;
    s_tx_chan = NULL;
    return ok;
}
