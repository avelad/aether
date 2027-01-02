/* V1's SX1262 as the Sub-GHz app's OOK receiver: board_sx1262_ook.h has the
 * contract.
 *
 * THE ENVELOPE IS THE RSSI, READ BY THE P4. The chip sits in GFSK continuous
 * receive behind its 234 kHz filter -- wide enough for a remote that is tens
 * of kHz off -- and this task sends GetRssiInst as fast as the bus allows.
 * Measured on V1 (SUBGHZ §8.5): ~12,000 reads a second sending the command
 * straight to the bus, a carrier switching from the floor to its level from
 * one read to the next, and Nice FLO and CAME remotes decoded by Flipper's own
 * decoders. The "fast RSSI" registers antirez's
 * ADS-B receiver sets (0x0807, 0x089b) put the floor at -86 dBm at 433 MHz,
 * so they stay untouched here.
 *
 * THE SLICER is board_subghz.cpp's, in dB: carrier on at 12 dB over a learned
 * floor, off under 9 (3 dB of hysteresis), the floor following quiet readings
 * slowly so the signal cannot raise it, run lengths from the readings'
 * timestamps, runs of a single reading (under 120 us) folded into their
 * neighbours, and 20 ms of quiet ending a frame.
 *
 * IT COSTS CORE 1 while it listens. The task gives the bus and the core away
 * when the air has been quiet for 5 ms -- between frames, where a gap costs
 * nothing -- and at least every 250 ms, so the idle task is fed. */
#include "board_sx1262_ook.h"

#include <math.h>

#include <algorithm>

#include "board.h"
#include "board_lora_lend.h"
#include "board_sx1262_spi.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "sx126x/sx126x_context.h"
#include "sx126x/sx126x_driver.h"

static const char *TAG = "sx1262_ook";

static constexpr uint32_t kFilterHz = 234300;
static constexpr int kFloorSamples = 2000;          /* ~0.1 s to learn the floor */
static constexpr float kOnDb = 12.0f, kOffDb = 9.0f;
static constexpr float kQuietDb = 6.0f;             /* readings the floor may follow */
static constexpr float kFloorRate = 1.0f / 4096.0f;
/* One read is ~83 us: a run shorter than ~1.5 reads is a single reading
 * across the threshold -- noise, or a sample that landed on an edge -- and a
 * remote's shortest symbol is several reads long. */
static constexpr int64_t kFoldUs = 120;
static constexpr int64_t kFrameEndUs = 20000;
static constexpr int64_t kQuietYieldUs = 5000, kYieldEveryUs = 20000, kYieldForceUs = 250000;

static TaskHandle_t s_task;
static volatile bool s_stop;
static volatile bool s_on;
static uint32_t s_hz;
static board_lora_run_sink s_sink;
static void *s_ctx;
static volatile float s_rssi = -127.0f;

static bool setup_locked(const void *c, uint32_t hz)
{
    uint8_t bw = SX126X_GFSK_BW_234300;
    if (sx126x_get_gfsk_bw_param(kFilterHz, &bw) != SX126X_STATUS_OK) {
        bw = SX126X_GFSK_BW_234300;
    }
    sx126x_mod_params_gfsk_t m = {};
    /* Nothing is decoded; the rate only has to suit the filter. */
    m.br_in_bps = 50000;
    m.fdev_in_hz = 25000;
    m.pulse_shape = SX126X_GFSK_PULSE_SHAPE_OFF;
    m.bw_dsb_param = (sx126x_gfsk_bw_t)bw;
    const uint16_t mhz = (uint16_t)(hz / 1000000u);
    return sx126x_set_standby(c, SX126X_STANDBY_CFG_XOSC) == SX126X_STATUS_OK &&
           sx126x_set_dio_irq_params(c, SX126X_IRQ_NONE, SX126X_IRQ_NONE, SX126X_IRQ_NONE, SX126X_IRQ_NONE) ==
               SX126X_STATUS_OK &&
           sx126x_set_pkt_type(c, SX126X_PKT_TYPE_GFSK) == SX126X_STATUS_OK &&
           sx126x_set_gfsk_mod_params(c, &m) == SX126X_STATUS_OK &&
           sx126x_cal_img_in_mhz(c, (uint16_t)(mhz - 5u), (uint16_t)(mhz + 5u)) == SX126X_STATUS_OK &&
           sx126x_set_standby(c, SX126X_STANDBY_CFG_XOSC) == SX126X_STATUS_OK &&
           sx126x_set_rf_freq(c, hz) == SX126X_STATUS_OK &&
           sx126x_set_rx_with_timeout_in_rtc_step(c, SX126X_RX_CONTINUOUS) == SX126X_STATUS_OK;
}

/* Runs out through a one-run delay, so a glitch shorter than kFoldUs can be
 * folded into the run before it, and the run after it with it. */
static int32_t s_pending;
static bool s_merge_next;

static void emit(int32_t run)
{
    const int32_t len = run > 0 ? run : -run;
    if (s_pending && (s_merge_next || len < kFoldUs)) {
        /* A glitch joins the run before it, and so does the run after it. */
        s_pending += s_pending > 0 ? len : -len;
        s_merge_next = !s_merge_next;
        return;
    }
    if (s_pending) {
        s_sink(s_pending, s_ctx);
    }
    s_pending = run;
}

static void flush(void)
{
    if (s_pending) {
        s_sink(s_pending, s_ctx);
    }
    s_pending = 0;
    s_merge_next = false;
}

static void rx_task(void *)
{
    bool ready = false;
    usp_cpp_bus_driver::Sx126xContext *c = nullptr;
    if (board_lora_lend_take(&s_stop)) {
        c = sx1262_chip();
        board_lora_lend_lock();
        ready = c && setup_locked(c, s_hz);
        board_lora_lend_unlock();
        if (!ready) {
            ESP_LOGW(TAG, "receive setup failed");
        }
    }

    float floor = 0.0f;
    double acc = 0.0;
    int learned = 0;
    bool level = false;
    int64_t edge = esp_timer_get_time();
    int64_t yielded = edge;
    uint32_t failed = 0;
    s_pending = 0;
    s_merge_next = false;
    if (ready) {
        ESP_LOGI(TAG, "listening on %lu Hz", (unsigned long)s_hz);
        board_lora_lend_lock();
    }
    while (ready && !s_stop) {
        const float dbm = sx1262_read_rssi_locked(c);
        const int64_t now = esp_timer_get_time();
        if (isnan(dbm)) {
            failed++;
            continue;
        }
        s_rssi = dbm;
        if (learned < kFloorSamples) {
            acc += dbm;
            if (++learned == kFloorSamples) {
                floor = (float)(acc / kFloorSamples);
                edge = now;
            }
            continue;
        }
        const bool on = level ? dbm > floor + kOffDb : dbm > floor + kOnDb;
        if (!on && dbm < floor + kQuietDb) {
            floor += (dbm - floor) * kFloorRate;
        }
        if (on != level) {
            const int32_t len = (int32_t)(now - edge);
            emit(level ? len : -len);
            level = on;
            edge = now;
        } else if (!level && now - edge >= kFrameEndUs) {
            /* A long quiet stretch ends the frame. */
            emit(-(int32_t)(now - edge));
            flush();
            edge = now;
        }
        /* Give the bus and the core away between frames, and in any case
         * now and then so the idle task runs. */
        const bool quiet = !level && now - edge >= kQuietYieldUs && now - yielded >= kYieldEveryUs;
        if (quiet || now - yielded >= kYieldForceUs) {
            board_lora_lend_unlock();
            vTaskDelay(1);
            board_lora_lend_lock();
            yielded = esp_timer_get_time();
        }
    }
    if (ready) {
        flush();
        sx126x_set_standby(c, SX126X_STANDBY_CFG_XOSC);
        board_lora_lend_unlock();
        if (failed) {
            ESP_LOGW(TAG, "%lu RSSI reads failed", (unsigned long)failed);
        }
    }
    board_lora_lend_give();
    s_rssi = -127.0f;
    s_task = nullptr;
    vTaskDeleteWithCaps(nullptr);
}

bool board_sx1262_ook_rx_start(uint32_t frequency_hz, board_lora_run_sink sink, void *ctx)
{
    if (s_on || s_task || !sink || board_lora_kind() != BOARD_LORA_SX1262) {
        return false;
    }
    if (!sx1262_spi_ready()) {
        return false;
    }
    s_hz = frequency_hz;
    s_sink = sink;
    s_ctx = ctx;
    s_stop = false;
    /* Core 1, away from LVGL's core 0. The stack in PSRAM, as code runs from
     * it (XIP): a plain xTaskCreate puts it in LP RAM, where every stack
     * access -- the SPI driver's transaction included -- is ~100 times slower,
     * and a read took ~470 us instead of ~83 (measured on V1). Priority 10:
     * at 3 a pulse came out merged with the next or stretched towards the
     * other symbol's width, which can decode with the wrong key. It still
     * gives the core away between frames. */
    if (xTaskCreatePinnedToCoreWithCaps(rx_task, "sx1262_ook", 4096, nullptr, 10, &s_task, 1, MALLOC_CAP_SPIRAM) !=
        pdPASS) {
        s_task = nullptr;
        return false;
    }
    s_on = true;
    return true;
}

void board_sx1262_ook_rx_stop(void)
{
    if (!s_on) {
        return;
    }
    s_on = false;
    s_stop = true;
    for (int i = 0; i < 100 && s_task; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

bool board_sx1262_ook_rx_running(void)
{
    return s_on;
}

float board_sx1262_ook_rx_rssi(void)
{
    return s_rssi;
}

/* --- transmitting: a carrier that is moved, never stopped -------------------
 *
 * The SX1262 has no OOK modem either, so the P4 keys it. It cannot turn the
 * carrier off and on again fast enough: leaving TX -- to FS, either standby or
 * RX, at any power and the shortest ramp -- keeps the chip busy for 690-720 us,
 * longer than a remote's 320 us gap. So the carrier stays on for the whole
 * list. SetRfFrequency takes effect in TX, in ~2 us of busy: every gap PARKS
 * it on another band, out of the receiver's reach.
 *
 * WHILE PARKED IT IS AT -9 dBm, the least register 0x0883 gives. That alone
 * does not make a gap: on the carrier's own frequency it is 33 dB down, and the
 * LR2021 a metre away hears one solid carrier. The MOVE makes the edge, and the
 * power changes on the parking side of it; the other way round, the weak
 * carrier on either side of a pulse made it ~50 us longer at that distance
 * (SUBGHZ §8.5).
 *
 * The parking spot is a band where the carrier is allowed: 869.525 MHz, the
 * 869.40-869.65 MHz sub-band that takes 500 mW at a 10 % duty cycle; or, for a
 * transmission near it, 433.92 MHz, where it may not pass 10 dBm: a stronger
 * pulse starts and ends with a shoulder at that power.
 *
 * FSK moves it too, between the two tones, by the frequency's registers: they
 * leave no BUSY behind, and a tyre sensor's 50 us half bits are shorter than
 * the ~35 us SetRfFrequency leaves plus the next one's transfer.
 *
 * A task on core 1 above everything but the system's own waits for each edge's
 * instant on esp_timer and writes then; every edge is the same write, so its
 * latency shifts them alike. Long runs sleep until 2 ms before their end. */
static constexpr uint32_t kParkHz = 869525000u, kParkNearHz = 433920000u;
static constexpr uint32_t kParkClearHz = 20000000u;
static constexpr int8_t kParkNearMaxDbm = 10;
/* Near 869.525 MHz: what 868 MHz takes (25 mW), but for the sub-band itself. */
static constexpr uint32_t kHighDutyLoHz = 869400000u, kHighDutyHiHz = 869650000u;
static constexpr int8_t kNearMaxDbm = 14;
static constexpr int8_t kMinDbm = -9, kMaxDbm = 22;
/* A power write goes out this long before the edge it prepares: it takes up to
 * ~35 us. A run with no room for the writes at its two ends keeps the power. */
static constexpr int64_t kPowerLeadUs = 45, kPowerRunUs = 150;

struct TxJob {
    uint32_t hz;
    uint32_t dev_hz; /* 0: on and off */
    int8_t dbm;
    const int32_t *pulses;
    size_t count;
    bool ok;
    int64_t late_max;
    TaskHandle_t waiter;
};

static bool parks_near(uint32_t hz)
{
    return (hz > kParkHz ? hz - kParkHz : kParkHz - hz) <= kParkClearHz;
}

/* Ends in TX, the carrier at `hz`. */
static bool tx_setup_locked(const void *c, uint32_t hz, int8_t dbm)
{
    /* The datasheet's +22 dBm PA setting, under which the power register is
     * close to the output in dBm. */
    sx126x_pa_cfg_params_t pa = {};
    pa.pa_duty_cycle = 0x04;
    pa.hp_max = 0x07;
    pa.device_sel = 0x00;
    pa.pa_lut = 0x01;
    return sx126x_set_standby(c, SX126X_STANDBY_CFG_XOSC) == SX126X_STATUS_OK &&
           sx126x_set_dio_irq_params(c, SX126X_IRQ_NONE, SX126X_IRQ_NONE, SX126X_IRQ_NONE, SX126X_IRQ_NONE) ==
               SX126X_STATUS_OK &&
           sx126x_set_pkt_type(c, SX126X_PKT_TYPE_GFSK) == SX126X_STATUS_OK &&
           sx126x_set_rf_freq(c, hz) == SX126X_STATUS_OK && sx126x_set_pa_cfg(c, &pa) == SX126X_STATUS_OK &&
           sx126x_set_tx_params(c, dbm, SX126X_RAMP_10_US) == SX126X_STATUS_OK &&
           sx126x_set_tx_cw(c) == SX126X_STATUS_OK;
}

static void wait_until(int64_t t)
{
    const int64_t left = t - esp_timer_get_time();
    if (left > 3000) {
        vTaskDelay(pdMS_TO_TICKS((left - 2000) / 1000));
    }
    while (esp_timer_get_time() < t) {
    }
}

static void wait_edge(TxJob *job, int64_t t)
{
    wait_until(t);
    job->late_max = std::max(job->late_max, esp_timer_get_time() - t);
}

/* The next run of one level, in microseconds; 0 at the end of the list. */
static int64_t next_run(const TxJob *job, size_t *i, bool *high)
{
    int64_t us = 0;
    for (; *i < job->count; (*i)++) {
        const int32_t run = job->pulses[*i];
        if (!run) {
            continue;
        }
        if (us && (run > 0) != *high) {
            break;
        }
        *high = run > 0;
        us += run > 0 ? run : -(int64_t)run;
    }
    return us;
}

static bool ook_send_locked(usp_cpp_bus_driver::Sx126xContext *c, TxJob *job)
{
    const bool near = parks_near(job->hz);
    const uint32_t park = near ? kParkNearHz : kParkHz;
    /* What it has on the parking spot at each end of a gap, and a pulse's ends. */
    const int8_t ends = near ? std::min(job->dbm, kParkNearMaxDbm) : job->dbm;
    if (!tx_setup_locked(c, park, ends)) {
        return false;
    }
    const uint32_t on_word = sx1262_freq_word(job->hz);
    const uint32_t off_word = sx1262_freq_word(park);
    int64_t t = esp_timer_get_time() + 500;
    bool ok = true;
    bool high = false;
    size_t i = 0;
    for (int64_t us = next_run(job, &i, &high); us && ok; us = next_run(job, &i, &high)) {
        const int64_t end = t + us;
        if (high) {
            wait_edge(job, t);
            ok = sx1262_set_freq_locked(c, on_word);
        } /* else the end of the pulse before parked it */
        const int8_t want = high ? job->dbm : kMinDbm;
        if (want != ends && us >= kPowerRunUs) {
            ok = ok && sx1262_tx_power_locked(c, want);
            wait_until(end - kPowerLeadUs);
            ok = ok && sx1262_tx_power_locked(c, ends);
        }
        if (high) {
            wait_edge(job, end);
            ok = sx1262_set_freq_locked(c, off_word) && ok;
        }
        t = end;
    }
    return ok;
}

static bool fsk_send_locked(usp_cpp_bus_driver::Sx126xContext *c, TxJob *job)
{
    if (!tx_setup_locked(c, job->hz, job->dbm)) {
        return false;
    }
    const uint32_t up = sx1262_freq_word(job->hz + job->dev_hz);
    const uint32_t down = sx1262_freq_word(job->hz - job->dev_hz);
    /* A receiver meets the carrier on the lower tone, where it idles. */
    bool ok = sx1262_tx_shift_locked(c, down);
    int64_t t = esp_timer_get_time() + 500;
    bool high = false;
    size_t i = 0;
    for (int64_t us = next_run(job, &i, &high); us && ok; us = next_run(job, &i, &high)) {
        wait_edge(job, t);
        ok = sx1262_tx_shift_locked(c, high ? up : down);
        t += us;
    }
    wait_until(t);
    return ok;
}

static void tx_task(void *arg)
{
    auto *job = static_cast<TxJob *>(arg);
    job->ok = false;
    job->late_max = 0;
    if (board_lora_lend_take(nullptr)) {
        usp_cpp_bus_driver::Sx126xContext *c = sx1262_chip();
        board_lora_lend_lock();
        if (c) {
            job->ok = job->dev_hz ? fsk_send_locked(c, job) : ook_send_locked(c, job);
            sx126x_set_standby(c, SX126X_STANDBY_CFG_XOSC);
        }
        board_lora_lend_unlock();
        board_lora_lend_give();
    }
    xTaskNotifyGive(job->waiter);
    vTaskDeleteWithCaps(nullptr);
}

bool board_sx1262_pulse_tx(uint32_t frequency_hz, int8_t dbm, uint32_t dev_hz, const int32_t *pulses, size_t count)
{
    if (!pulses || count < 2 || s_on || board_lora_kind() != BOARD_LORA_SX1262 || !sx1262_spi_ready()) {
        return false;
    }
    int64_t total = 0;
    for (size_t i = 0; i < count; i++) {
        total += pulses[i] > 0 ? pulses[i] : -(int64_t)pulses[i];
    }
    int8_t power = std::clamp(dbm, kMinDbm, kMaxDbm);
    if (parks_near(frequency_hz) && (frequency_hz < kHighDutyLoHz || frequency_hz > kHighDutyHiHz)) {
        power = std::min(power, kNearMaxDbm);
    }
    TxJob job = {frequency_hz, dev_hz, power, pulses, count, false, 0, xTaskGetCurrentTaskHandle()};
    /* Priority 20: above every task but esp_timer's (22) and the IPC ones. */
    TaskHandle_t t = nullptr;
    if (xTaskCreatePinnedToCoreWithCaps(tx_task, "sx1262_tx", 4096, &job, 20, &t, 1, MALLOC_CAP_SPIRAM) !=
        pdPASS) {
        return false;
    }
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    ESP_LOGI(TAG, "%s TX %lu Hz +/-%lu Hz %d dBm: %u runs, %lld ms, worst edge %lld us late, %s",
        dev_hz ? "FSK" : "OOK", (unsigned long)frequency_hz, (unsigned long)dev_hz, power, (unsigned)count,
        total / 1000, job.late_max, job.ok ? "done" : "failed");
    return job.ok;
}
