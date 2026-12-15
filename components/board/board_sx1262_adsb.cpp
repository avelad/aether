/* ADS-B on V1's SX1262: board.h has the contract, board_sx1262_adsb.h the seam.
 *
 * The SX1262's datasheet stops at 960 MHz and its GFSK modem cannot follow
 * Mode S pulses, but its own CPU can read its RSSI register far faster than
 * SPI can. antirez/sx1262-adsb (vendored verbatim in libraries/sx1262-adsb)
 * loads Semtech's spectral-scan program into the radio's RAM with its scan
 * loop replaced: the radio reads RSSI every 0.75 us through the 1 MHz GFSK
 * filter, keeps an 80-sample running mean, and when that rises 2.5 dB above
 * the floor it keeps 84 samples before the crossing and 172 after. The P4
 * reads the 256 samples and re-arms; a decoder fits Mode S bits to the
 * measured shape of the filter's response and accepts a word only through
 * its 24-bit CRC. This file is the seam: their radio_bus.h over LILYGO's
 * SX126x HAL on the shared SPI2, the borrowed radio, and two tasks.
 *
 * - THE RADIO TASK (core 1, priority 2, as the LR2021's receiver) borrows the
 *   radio from Meshtastic in the background, runs the program's self-test
 *   (it reads a writable register instead of RF and checks every byte the
 *   program keeps), then polls once a tick. antirez polls every 250 us from a
 *   timer on the T3-S3 and once a tick on the T-Echo; a tick here keeps the
 *   SPI2 bus and core 1 free for the keyboard's radios and the UI, at the cost
 *   of up to a millisecond between a capture and the next arm (one capture is
 *   held at a time, so a reply in that gap is missed).
 *
 * - THE DECODER TASK runs at the idle priority on either core, and only on
 *   cycles nothing else wants. A capture costs a few ms to ~720 ms (a
 *   minute's average 11-363 ms on V1), its workspace in PSRAM: V1 cannot spare 46.5 KB
 *   of internal RAM. At priority 1 the long ones starved IDLE1 past the task
 *   watchdog. Captures wait in a queue; past 8 of them only those shaped like
 *   replies get in, and past half of it only long ones -- antirez's
 *   admission, unchanged (ordering by strength instead made it worse: the
 *   strongest captures were not Mode S). Its state lives for good once made
 *   (decoder_init has no inverse); a stop empties the queue and a word from
 *   before the latest start is dropped.
 *
 * The decoder hands over 56- or 112-bit words its CRC has accepted. They
 * reach svc_adsb through the same sink as the LR2021's packets, written as
 * the chips the LR2021 would have produced -- 13 chips of silence, then "10"
 * for a 1 and "01" for a 0 -- so adsb_from_chips() checks them again and one
 * table holds both radios' aircraft. The simulator's replay does the same.
 *
 * Measured on V1 at a window, external antenna, 1089.8 MHz, beside an
 * LR2021 decoding 115-466 messages a minute: 0-4 valid words a minute, 0-2
 * even when the decoder kept up. The replies are too weak at 1090 MHz for a
 * chip specified to 960 MHz and matched for 868 (TRAFFIC §8.7). */
#include "board_sx1262_adsb.h"

#include <algorithm>
#include <atomic>
#include <string.h>

#include "board_lora_lend.h"
#include "sx1262_adsb_chips.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "sx126x.h"
#include "sx126x/sx126x_context.h"
#include "sx126x/sx126x_driver.h"
#include "sx126x_hal.h"

extern "C" {
#include "../../libraries/sx1262-adsb/main/radio_bus.h"
#include "../../libraries/sx1262-adsb/main/tuning.h"
}

static const char *TAG = "sx_adsb";

static constexpr unsigned kQueue = 32;        /* captures waiting for the decoder */
static constexpr unsigned kUnchecked = 8;     /* past this, the shape decides */
static constexpr int64_t kRecalMs = 60000;    /* antirez's floor refresh */
static constexpr int kSelfTestTries = 3;
static constexpr int kBodySamples = 160;      /* 120 us at 0.75 us a sample */

static TaskHandle_t s_radio_task;
static QueueHandle_t s_captures;
static SemaphoreHandle_t s_sink_lock;
static board_adsb_sink s_sink;
static void *s_sink_ctx;
static volatile bool s_stop, s_on, s_listening;
static std::atomic<int> s_decoder{0};         /* 0 starting, 1 ready, -1 failed */
static std::atomic<bool> s_broken{false};     /* the radio program failed its self-test */
static std::atomic<int64_t> s_since_ms{0};
static std::atomic<uint32_t> s_detections{0}, s_filtered{0}, s_full{0}, s_words{0};
static std::atomic<uint32_t> s_decoded{0}, s_decode_ms{0}, s_decode_max_ms{0};
static const void *s_sx;                      /* the borrowed chip's HAL context */

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

/* --- the decoder's workspace --------------------------------------------- */

/* decoder.c asks for its 46.5 KB workspace in internal RAM before PSRAM (its
 * heap_caps_calloc is renamed to this one at compile time). Internal RAM is
 * what the microSD and the SPI driver allocate DMA buffers from on every
 * transfer, so grant it only while 64 KB stay free after it; otherwise answer
 * NULL and decoder.c falls back to calloc, which is PSRAM here. */
static constexpr size_t kInternalReserve = 64 * 1024;

extern "C" void *sx1262_adsb_heap_caps_calloc(size_t n, size_t size, uint32_t caps)
{
    if (caps & MALLOC_CAP_INTERNAL) {
        const size_t bytes = n * size;
        if (heap_caps_get_free_size(MALLOC_CAP_INTERNAL) < bytes + kInternalReserve ||
            heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) < bytes) {
            return nullptr;
        }
    }
    return heap_caps_calloc(n, size, caps);
}

/* --- their radio_bus.h ---------------------------------------------------- */

/* Every exchange goes through two DMA buffers made once. Semtech's HAL builds
 * each transaction in arrays on the caller's stack, which is in PSRAM and
 * not cache-line aligned, so ESP-IDF would allocate an internal DMA bounce
 * buffer for every transfer. With Traffic open that pool runs dry
 * on V1: the allocation fails, writes and reads come back as radio faults,
 * and for a read ESP-IDF's error path copies from an unset pointer and
 * panics. Reads are clocked in whole cache lines, as the RX side requires
 * (the extra bytes only read further registers); writes need no alignment
 * and are sent at their own length. */
static constexpr size_t kDmaAlign = CONFIG_CACHE_L1_CACHE_LINE_SIZE;
static constexpr size_t kDmaBytes = 320;      /* RADIO_SPI_BYTES, in whole lines */
static_assert(kDmaBytes % kDmaAlign == 0 && kDmaBytes >= RADIO_SPI_BYTES, "one exchange, whole cache lines");
static uint8_t *s_dma_tx, *s_dma_rx;

static bool dma_buffers(void)
{
    if (!s_dma_tx) {
        s_dma_tx = static_cast<uint8_t *>(
            heap_caps_aligned_alloc(kDmaAlign, kDmaBytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
    }
    if (!s_dma_rx) {
        s_dma_rx = static_cast<uint8_t *>(
            heap_caps_aligned_alloc(kDmaAlign, kDmaBytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
    }
    return s_dma_tx && s_dma_rx;
}

/* One transfer, woken and waited on as Semtech's HAL does. A read is full
 * duplex: the bytes clocked back during the command are the chip's status,
 * as their driver expects. */
static bool dma_exchange(const uint8_t *tx, uint8_t *rx, size_t n, bool read)
{
    auto *ctx = const_cast<usp_cpp_bus_driver::Sx126xContext *>(
        static_cast<const usp_cpp_bus_driver::Sx126xContext *>(s_sx));
    const size_t clocked = read ? (n + kDmaAlign - 1) & ~(kDmaAlign - 1) : n;
    if (!ctx->initialized || clocked > kDmaBytes || !ctx->Wakeup()) {
        return false;
    }
    memcpy(s_dma_tx, tx, n);
    memset(s_dma_tx + n, 0, clocked - n);
    if (read) {
        if (!ctx->bus->WriteRead(s_dma_tx, s_dma_rx, clocked)) {
            return false;
        }
        memcpy(rx, s_dma_rx, n);
    } else if (!ctx->bus->Write(s_dma_tx, n)) {
        return false;
    }
    return ctx->WaitWhileBusy();
}

/* One SPI transaction under the radio's lock. Their driver wants the whole
 * exchange; reads are told apart by opcode, the rest are writes. SetSleep
 * stays on the HAL, which keeps the chip's sleep state for its wake-up. */
extern "C" int radio_exchange(const uint8_t *tx, uint8_t *rx, size_t n)
{
    bool read = false;
    switch (tx[0]) {
    case 0x1d:            /* ReadRegister */
    case 0xc0:            /* GetStatus */
    case 0x17:            /* GetDeviceErrors */
    case 0x11:            /* GetPacketType */
        read = true;
        break;
    default:
        break;
    }
    if (!s_sx || n == 0) {
        return RADIO_BAD_RESPONSE;
    }
    board_lora_lend_lock();
    const bool ok = tx[0] == 0x84 ? sx126x_hal_write(s_sx, tx, (uint16_t)n, nullptr, 0) == SX126X_HAL_STATUS_OK
                                  : dma_exchange(tx, rx, n, read);
    board_lora_lend_unlock();
    return ok ? 0 : RADIO_BAD_RESPONSE;
}

/* The reset line is on the XL9535, as the driver drives it. */
extern "C" void radio_reset_pin(bool high)
{
    const auto *ctx = static_cast<const usp_cpp_bus_driver::Sx126xContext *>(s_sx);
    if (ctx && ctx->reset_callback) {
        ctx->reset_callback(high);
    }
}

extern "C" uint32_t radio_clock_us(void)
{
    return (uint32_t)esp_timer_get_time();
}

extern "C" void radio_delay_us(unsigned us)
{
    esp_rom_delay_us(us);
}

/* DIO3's TCXO voltage: 1.6 V, the SX126x driver's default, which is what
 * LILYGO's V1 driver constructs the radio with. */
extern "C" unsigned radio_tcxo(void)
{
    return SX126X_TCXO_CTRL_1_6V;
}

/* --- the decoder's side --------------------------------------------------- */

/* The capture's level while the reply is on: the strongest quarter of the
 * samples over the 120 us after the preamble, as RSSI in half-dB (the
 * program's codes are -2 x dBm). */
static int16_t body_rssi_x2(const Capture &c, int anchor)
{
    uint8_t s[kBodySamples];
    const int from = std::max(0, std::min(anchor, SAMPLES - 1));
    const int n = std::min(kBodySamples, SAMPLES - from);
    memcpy(s, c.raw + from, (size_t)n);
    std::nth_element(s, s + n / 4, s + n);
    return (int16_t)-s[n / 4];
}

static void report(const Result *r)
{
    /* A support trace for a DF11 the decoder stacked, or a word from a capture
     * made before the latest start: not this session's to report. */
    if (!r->length || r->evidence_index || r->capture.last_ms < s_since_ms.load()) {
        return;
    }
    uint8_t chips[SX1262_ADSB_CHIP_BYTES];
    if (!sx1262_adsb_chips(r->word, r->length, chips)) {
        return;
    }
    const int16_t rssi_x2 = body_rssi_x2(r->capture, r->anchor);
    xSemaphoreTake(s_sink_lock, portMAX_DELAY);
    if (s_sink) {
        s_sink(s_sink_ctx, chips, sizeof chips, rssi_x2);
        s_words++;
    }
    xSemaphoreGive(s_sink_lock);
}

static void decoder_task(void *)
{
    if (!decoder_init(report) || !decoder_self_test()) {
        ESP_LOGE(TAG, "decoder did not start");
        s_decoder = -1;
        vTaskDelete(nullptr);
        return;
    }
    ESP_LOGI(TAG, "decoder ready, workspace in %s RAM, %u KB internal free (%u KB in one block)",
        decoder_workspace_internal() ? "internal" : "PSRAM",
        (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
        (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
    s_decoder = 1;
    static Capture c;
    for (;;) {
        bool got = xQueueReceive(s_captures, &c, 0) == pdTRUE;
        if (!got && !decoder_idle(now_ms())) {
            got = xQueueReceive(s_captures, &c, pdMS_TO_TICKS(100)) == pdTRUE;
        }
        if (got) {
            const int64_t t0 = esp_timer_get_time();
            decoder_capture(&c);
            const auto ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
            s_decoded++;
            s_decode_ms += ms;
            if (ms > s_decode_max_ms) {
                s_decode_max_ms = ms;
            }
        }
        vTaskDelay(1);
    }
}

/* --- the radio's side ----------------------------------------------------- */

static int arm_channel(Capture *c)
{
    int err = radio_calibrate(&c->floor, &c->threshold);
    if (!err) {
        err = radio_arm(c->threshold);
    }
    return err;
}

static void admit(const Capture &c)
{
    const ReplyShape shape = decoder_candidate(&c);
    const unsigned waiting = uxQueueMessagesWaiting(s_captures);
    const ReplyShape needed = waiting < kQueue / 2 ? SHORT_REPLY : LONG_REPLY;
    if (waiting >= kUnchecked && shape < needed) {
        s_filtered++;
    } else if (xQueueSend(s_captures, &c, 0) != pdTRUE) {
        s_full++;
    }
}

/* Listen until stopped or asked to give the radio back; the error that ended
 * it, 0 for either of those. */
static int listen(void)
{
    Capture c = {};
    c.dial_hz = DEFAULT_HZ;
    int err = radio_start(false);
    if (!err) {
        err = arm_channel(&c);
    }
    if (err) {
        return err;
    }
    ESP_LOGI(TAG, "listening at %lu Hz, floor %.1f dBm, %s antenna", (unsigned long)c.dial_hz, -c.floor / 2.0,
        board_lora_antenna() == BOARD_ANT_EXTERNAL ? "external" : "internal");
    int64_t last_armed = now_ms();
    int64_t calibrated = last_armed;
    uint32_t minute_d = s_detections;
    uint32_t minute_f = s_filtered;
    uint32_t minute_w = s_words;
    uint32_t minute_n = s_decoded;
    uint32_t minute_ms = s_decode_ms;
    while (!s_stop && !board_lora_lend_yield_wanted()) {
        vTaskDelay(1);
        uint8_t state = 0;
        err = radio_state(&state);
        if (err) {
            return err;
        }
        const int64_t now = now_ms();
        const bool recalibrate = now - calibrated >= kRecalMs;
        if (state == SCAN_COMPLETE) {
            c.first_ms = last_armed;
            c.last_ms = now;
            err = radio_read(c.raw);
            if (err) {
                return err;
            }
            c.block = ++s_detections;
            /* The next capture starts before this one is judged. */
            err = recalibrate ? 0 : radio_arm(c.threshold);
            if (err) {
                return err;
            }
            admit(c);
        } else if (state != SCAN_ARMED) {
            return RADIO_BAD_STATE;
        }
        if (recalibrate) {
            err = state == SCAN_ARMED ? radio_finish() : 0;
            if (!err) {
                err = arm_channel(&c);
            }
            if (err) {
                return err;
            }
            calibrated = now_ms();
            /* One line a recalibration, so a field test can be followed. */
            const uint32_t n = s_decoded - minute_n;
            ESP_LOGI(TAG,
                "minute: %lu captures, %lu filtered, %lu decoded (%lu ms each, %lu at most), %lu words, "
                "floor %.1f dBm",
                (unsigned long)(s_detections - minute_d), (unsigned long)(s_filtered - minute_f), (unsigned long)n,
                (unsigned long)(n ? (s_decode_ms - minute_ms) / n : 0), (unsigned long)s_decode_max_ms.load(),
                (unsigned long)(s_words - minute_w), -c.floor / 2.0);
            minute_d = s_detections;
            minute_f = s_filtered;
            minute_w = s_words;
            minute_n = s_decoded;
            minute_ms = s_decode_ms;
            s_decode_max_ms = 0;
        }
        last_armed = now_ms();
    }
    return 0;
}

static void radio_task(void *)
{
    int self_test_failures = 0;
    bool waiting_said = false;
    while (!s_stop) {
        if (s_decoder.load() == 0) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        if (s_decoder.load() < 0 || s_broken.load()) {
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        if (!board_lora_lend_take_background()) {
            if (!waiting_said) {
                ESP_LOGI(TAG, "waiting for the SX1262");
            }
            waiting_said = true;
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        waiting_said = false;
        auto *chip = board_lora_lend_sx1262();
        s_sx = chip ? chip->context() : nullptr;
        int err = radio_self_test();
        if (err) {
            self_test_failures++;
            ESP_LOGW(TAG, "the radio program failed its self-test (0x%x, %d of %d)", err, self_test_failures,
                kSelfTestTries);
            if (self_test_failures >= kSelfTestTries) {
                s_broken = true;
            }
        } else {
            const uint32_t d0 = s_detections;
            const uint32_t f0 = s_filtered;
            const uint32_t q0 = s_full;
            const uint32_t w0 = s_words;
            const int64_t t0 = now_ms();
            s_listening = true;
            err = listen();
            s_listening = false;
            /* One line a session: what the program captured, what the shape
             * check kept out, what found the queue full, what decoded. */
            ESP_LOGI(TAG, "%lld ms: %lu captures, %lu filtered, %lu queue full, %lu words%s",
                (long long)(now_ms() - t0), (unsigned long)(s_detections - d0),
                (unsigned long)(s_filtered - f0), (unsigned long)(s_full - q0), (unsigned long)(s_words - w0),
                err ? ", radio fault" : "");
        }
        s_sx = nullptr;
        board_lora_lend_give();          /* resets the chip: the program goes */
        if (err) {
            vTaskDelay(pdMS_TO_TICKS(1000));
        } else if (!s_stop) {
            ESP_LOGI(TAG, "yielded the SX1262 to an app");
        }
    }
    s_radio_task = nullptr;
    vTaskDeleteWithCaps(nullptr);
}

bool sx1262_adsb_start(board_adsb_sink sink, void *ctx)
{
    if (s_on) {
        return true;
    }
    if (!sink || s_radio_task || s_decoder.load() < 0 || s_broken.load()) {
        return false;
    }
    /* The decoder is made the first time and kept: decoder_init() has no
     * inverse. It starts itself on its own task, because its self-test
     * decodes a waveform and this is called from the UI. */
    if (!dma_buffers()) {
        ESP_LOGE(TAG, "no DMA memory for the SX1262 reads");
        return false;
    }
    if (!s_captures) {
        s_sink_lock = xSemaphoreCreateMutex();
        s_captures = xQueueCreateWithCaps(kQueue, sizeof(Capture), MALLOC_CAP_SPIRAM);
        if (!s_sink_lock || !s_captures ||
            xTaskCreatePinnedToCoreWithCaps(decoder_task, "sx_adsb_dec", 24576, nullptr, tskIDLE_PRIORITY,
                nullptr, tskNO_AFFINITY, MALLOC_CAP_SPIRAM) != pdPASS) {
            ESP_LOGE(TAG, "no memory for the decoder");
            return false;
        }
    }
    xSemaphoreTake(s_sink_lock, portMAX_DELAY);
    s_sink = sink;
    s_sink_ctx = ctx;
    xSemaphoreGive(s_sink_lock);
    s_since_ms = now_ms();
    s_detections = 0;
    s_stop = false;
    s_on = true;
    /* Core 1, stack in PSRAM. A plain xTaskCreate puts the stack wherever
     * internal memory is free, LP RAM included, where every stack access is
     * far slower: there a capture took 1.6 ms to read and 4.8 ms from full to
     * re-armed, the receiver deaf for 22-35 % of the time, against 0.39 and
     * 1.06 ms in HP RAM or PSRAM (measured on V1). */
    if (xTaskCreatePinnedToCoreWithCaps(radio_task, "sx_adsb", 6144, nullptr, 2, &s_radio_task, 1,
            MALLOC_CAP_SPIRAM) != pdPASS) {
        s_radio_task = nullptr;
        s_on = false;
        return false;
    }
    return true;
}

void sx1262_adsb_stop(void)
{
    if (!s_on) {
        return;
    }
    s_on = false;
    s_stop = true;
    /* A poll is a tick; a forced end of capture, a calibration or a wait for
     * the radio is at most a few hundred milliseconds. */
    for (int i = 0; i < 200 && s_radio_task; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (s_radio_task) {
        ESP_LOGW(TAG, "receiver task did not stop");
    }
    xSemaphoreTake(s_sink_lock, portMAX_DELAY);
    s_sink = nullptr;
    xSemaphoreGive(s_sink_lock);
    xQueueReset(s_captures);
}

bool sx1262_adsb_running(void)
{
    return s_on;
}

bool sx1262_adsb_listening(void)
{
    return s_listening;
}

uint32_t sx1262_adsb_detections(void)
{
    return s_detections;
}
