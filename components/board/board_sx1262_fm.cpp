/* V1's SX1262 as the walkie's FM radio: board_sx1262_fm.h has the contract,
 * sx1262_fm_dsp.h the arithmetic, docs/apps/WALKIE.md the measurements.
 *
 * RECEIVING has two states. LISTENING reads the level at the channel's centre
 * for 2 ms in every 10, so core 1 stays free while nobody talks. A level above
 * the floor is probed across the filter's edge (sx_fm_pick), which both tells
 * a carrier on this channel from noise or a neighbour and finds where to tune,
 * whatever the two crystals' error. FOLLOWING then takes the signs of I and Q
 * from the chip's pins (sx1262_sign.h) until the carrier goes. Twice a second
 * the pins go back to SPI for 0.2 ms: a reading of the level, and the bus and
 * the radio's lock offered to whoever waits. One bit follows the strongest
 * signal in 58 kHz, so beside a stronger neighbour FOLLOWING reads the RSSI on
 * the filter's edge instead, 12,500 times a second: a narrower filter and a
 * noisier voice.
 *
 * TRANSMITTING is a plain carrier moved by SetRfFrequency every 60 us.
 *
 * The RSSI's rate and the transmitter's come from a timer's interrupt that talks to the chip by itself
 * (sx1262_paced.h); the tasks here only fill or empty its ring. Every 10 ms
 * these two offer the bus and the radio's lock to whoever waits for them. */
#include "board_sx1262_fm.h"

#include <math.h>

#include <algorithm>

#include "board.h"
#include "board_lora_lend.h"
#include "board_sx1262_spi.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "radio_bus.h"
#include "sx1262_fm_dsp.h"
#include "sx1262_paced.h"
#include "sx1262_sign.h"
#include "sx1262_sign_cap.h"
#include "sx126x/sx126x_context.h"
#include "sx126x/sx126x_driver.h"

using usp_cpp_bus_driver::Sx126xContext;

static const char *TAG = "sx1262_fm";

/* ---- both ways ----------------------------------------------------------- */

/* Lets go of the radio's lock and the bus for an instant between two of the
 * interrupt's commands. In front of everything on this core while it lasts, or
 * the chip would wait for whoever got in the way. */
static void offer_radio(Sx126xContext *c, bool sending, uint32_t word)
{
    static constexpr UBaseType_t kInFront = 20; /* under esp_timer's 22 */
    const UBaseType_t mine = uxTaskPriorityGet(nullptr);
    vTaskPrioritySet(nullptr, kInFront);
    sx1262_paced_pause();
    board_lora_lend_unlock();
    esp_rom_delay_us(10);
    board_lora_lend_lock();
    if (sx1262_paced_dirty()) {
        if (sending) {
            sx1262_set_freq_locked(c, word);
        } else {
            sx1262_read_rssi_locked(c);
        }
    }
    sx1262_paced_resume();
    vTaskPrioritySet(nullptr, mine);
}

/* ---- receiving ---------------------------------------------------------- */

static constexpr int kBlock = SX_FM_RX_RATE / 100;                  /* readings in 10 ms */
static constexpr int kLook = 24;                    /* readings behind one level */
static constexpr int kIdleSamples = 156;            /* 10 ms of FM16 */
static constexpr int64_t kIdleUs = 9984;            /* that many, exactly */
static constexpr int64_t kSettleUs = 500;           /* a retune, and the filter's memory */
static constexpr uint32_t kRxPeriodUs = 1000000 / SX_FM_RX_RATE;
static constexpr int kSilentPasses = 20;            /* passes of 5 ms without a reading: a fault */
static constexpr float kQuietRise = 0.02f;          /* dB in 10 ms */
static constexpr int kSetupTries = 3;

static TaskHandle_t s_task;
static volatile bool s_stop;
static volatile bool s_on;
static uint32_t s_hz;
static board_lora_fm_sink s_sink;
static void *s_ctx;
static volatile float s_rssi = -127.0f;
static volatile uint32_t s_restarts;

struct RxStats {
    uint32_t calls, rejected, reads, late, failed;
    uint32_t signs, lost, peeks; /* followed by I/Q, of them cut by an overrun, register reads */
    uint32_t dsp_us, signs_ms, peek_us; /* of the decoder, of I/Q, of the longest read */
};

static bool rx_setup_locked(const void *c, uint32_t hz, sx126x_gfsk_bw_t filter)
{
    sx126x_mod_params_gfsk_t m = {};
    /* Nothing is decoded; the rate sets how fast the chip averages its RSSI. */
    m.br_in_bps = 4800;
    m.fdev_in_hz = 2500;
    m.pulse_shape = SX126X_GFSK_PULSE_SHAPE_OFF;
    m.bw_dsb_param = filter;
    const uint16_t mhz = (uint16_t)(hz / 1000000u);
    return sx126x_set_standby(c, SX126X_STANDBY_CFG_XOSC) == SX126X_STATUS_OK &&
           sx126x_set_dio_irq_params(c, SX126X_IRQ_NONE, SX126X_IRQ_NONE, SX126X_IRQ_NONE, SX126X_IRQ_NONE) ==
               SX126X_STATUS_OK &&
           sx126x_set_pkt_type(c, SX126X_PKT_TYPE_GFSK) == SX126X_STATUS_OK &&
           sx126x_set_gfsk_mod_params(c, &m) == SX126X_STATUS_OK &&
           sx126x_cal_img_in_mhz(c, (uint16_t)(mhz - 6u), (uint16_t)(mhz + 6u)) == SX126X_STATUS_OK &&
           sx126x_set_standby(c, SX126X_STANDBY_CFG_XOSC) == SX126X_STATUS_OK &&
           sx126x_set_rf_freq(c, hz) == SX126X_STATUS_OK &&
           sx126x_set_rx_with_timeout_in_rtc_step(c, SX126X_RX_CONTINUOUS) == SX126X_STATUS_OK;
}

static bool rx_narrow_locked(const void *c)
{
    return rx_setup_locked(c, s_hz, SX126X_GFSK_BW_9700);
}

static void wait_until(int64_t t)
{
    while (esp_timer_get_time() < t) {
    }
}

/* The mean level `offset` Hz from the channel; NAN when the bus fails. */
static float look_locked(Sx126xContext *c, int offset)
{
    if (!sx1262_set_freq_locked(c, sx1262_freq_word(s_hz + (uint32_t)offset))) {
        return NAN;
    }
    wait_until(esp_timer_get_time() + kSettleUs);
    float sum = 0.0f;
    for (int i = 0; i < kLook; i++) {
        sum += sx1262_read_rssi_locked(c);
    }
    return sum / kLook;
}

static void deliver(const int16_t *audio, size_t n, float dbm)
{
    s_rssi = dbm;
    /* The sum is an integer and the noise is a couple of units: weigh it up. */
    static constexpr uint32_t kWeight = 4096;
    if (s_sink) {
        s_sink(audio, n, (uint64_t)(sx_fm_power(dbm) * kWeight), kWeight, s_ctx);
    }
}

/* Follows one transmission, from the edge the chip is tuned to until its
 * carrier goes. `lost` is what the edge takes off the level, `quiet` the level
 * to report without one. False when the bus fails. */
static bool follow(Sx126xContext *c, float centre, float lost, float floor, float quiet, RxStats *st)
{
    static int16_t audio[2 * kBlock + 2];
    /* Gone when what is left on the edge is nearer the floor than the carrier. */
    const float gone = floor + std::min(3.0f, 0.5f * (centre - lost - floor));
    sx_fm_rx_t rx;
    sx_fm_rx_init(&rx);
    float prev = centre - lost;
    float sum = 0.0f;
    int count = 0;
    int silent = 0;
    size_t n = 0;
    bool offer = false;
    bool gone_quiet = false;

    board_lora_lend_lock();
    const sx1262_paced_cfg_t pace = {.period_us = kRxPeriodUs, .busy_pin = c->busy_pin, .send = false, .word = 0};
    bool ok = !isnan(sx1262_read_rssi_locked(c)) && sx1262_paced_start(&pace);
    while (ok && !s_stop && !gone_quiet && silent < kSilentPasses) {
        vTaskDelay(pdMS_TO_TICKS(5));
        silent++;
        uint8_t v;
        uint8_t periods;
        while (!gone_quiet && sx1262_paced_get(&v, &periods)) {
            silent = 0;
            const float dbm = -(float)v / 2.0f;
            /* The periods up to this reading: one, or more after a gap. */
            for (int i = 1; i <= periods && !gone_quiet; i++) {
                const float at = prev + (dbm - prev) * (float)i / (float)periods;
                n += sx_fm_rx(&rx, at, audio + n);
                sum += at;
                if (++count < kBlock) {
                    continue;
                }
                const float mean = sum / kBlock;
                gone_quiet = mean <= gone;
                deliver(audio, n, gone_quiet ? quiet : mean + lost);
                n = 0;
                sum = 0.0f;
                count = 0;
            }
            prev = dbm;
        }
        offer = !offer;
        if (offer) {
            offer_radio(c, false, 0);
        }
    }
    sx1262_paced_stats_t ps;
    sx1262_paced_stats(&ps);
    st->reads += ps.done;
    st->late += ps.late;
    sx1262_paced_stop();
    board_lora_lend_unlock();
    ok = ok && silent < kSilentPasses;
    if (!ok) {
        st->failed++;
    }
    return ok;
}

/* ---- receiving: the signs of I and Q ------------------------------------- */

static constexpr uint16_t kPinsReg = 0x0587;        /* what the chip puts on BUSY and MISO */
static constexpr uint8_t kPinsSigns = 0xE4;
static constexpr int kMisoPin = 4;                  /* V1's SPI2, the only board with this chip */
static constexpr int64_t kPeekUs = 500000;
static constexpr int kGoneBlocks = 10;              /* blocks of 1 ms behind one verdict */
/* The channel's share of the power: 0.2 for noise alone, 0.33 for a carrier
 * level with the noise, 0.95 for one 15 dB over it. */
static constexpr float kGoneShare = 0.27f;
/* A wider filter also lets more noise in: 58.6 kHz against 9.7. */
static constexpr float kWiderDb = 7.8f;
static constexpr float kNeighbourDb = 3.0f;

enum class Followed { kDone, kLost, kFailed };

/* BUSY may be the clock, so nobody waits for it. */
static bool pins_write(Sx126xContext *c, uint8_t value)
{
    static uint8_t *s_cmd;
    static constexpr size_t kLine = CONFIG_CACHE_L1_CACHE_LINE_SIZE;
    if (!s_cmd) {
        s_cmd = static_cast<uint8_t *>(
            heap_caps_aligned_calloc(kLine, 1, kLine, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL));
        if (!s_cmd) {
            return false;
        }
    }
    s_cmd[0] = 0x0D; /* WriteRegister */
    s_cmd[1] = kPinsReg >> 8;
    s_cmd[2] = kPinsReg & 0xFF;
    s_cmd[3] = value;
    const bool ok = c->bus->Write(s_cmd, 4);
    esp_rom_delay_us(20);
    return ok;
}

/* The pins back to SPI, proved by reading the register. A chip left without
 * its BUSY would answer nobody, Meshtastic included, so the last resort is to
 * reset it and set it up as at boot. */
static bool pins_back(Sx126xContext *c, uint8_t was)
{
    for (int i = 0; i < 3; i++) {
        uint8_t now = 0;
        if (pins_write(c, was) && sx126x_read_register(c, kPinsReg, &now, 1) == SX126X_STATUS_OK && now == was) {
            return true;
        }
    }
    ESP_LOGE(TAG, "the chip did not give its pins back: reset");
    auto *chip = board_lora_lend_sx1262();
    const int32_t spi_hz = c->frequency_hz;
    if (!chip || !chip->Deinit(false) || !chip->Init(spi_hz)) {
        ESP_LOGE(TAG, "the SX1262 did not come back");
    }
    return false;
}

/* The chip behind its 58.6 kHz filter, beside the channel as sx1262_sign.h
 * wants it. Returns the level there, NAN when the bus fails. */
static float signs_tune_locked(Sx126xContext *c)
{
    if (!rx_setup_locked(c, s_hz + SX_SIGN_OFFSET, SX126X_GFSK_BW_58600)) {
        return NAN;
    }
    wait_until(esp_timer_get_time() + kSettleUs);
    float sum = 0.0f;
    for (int i = 0; i < kLook; i++) {
        sum += sx1262_read_rssi_locked(c);
    }
    return sum / kLook;
}

/* One transmission from its signs, from a tuned chip to the carrier's end.
 * `level` is the carrier's, `quiet` the one to report without it. The chip
 * stays lent and nobody else talks to it, so this holds the bus alone and
 * leaves the radio's state to whoever asks for it. */
static Followed follow_signs(Sx126xContext *c, float level, float quiet, RxStats *st)
{
    static EXT_RAM_BSS_ATTR int16_t s_audio[SX_CAP_BLOCK / SX_SIGN_OUT + 64];
    static sx_sign_t *s_dsp;
    if (!s_dsp) {
        s_dsp = static_cast<sx_sign_t *>(heap_caps_malloc(sizeof *s_dsp, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    }
    uint8_t was = 0;
    if (!s_dsp || !sx_cap_open()) {
        return Followed::kLost;
    }
    sx_sign_init(s_dsp);
    radio_bus_lock();
    if (sx126x_read_register(c, kPinsReg, &was, 1) != SX126X_STATUS_OK || was == kPinsSigns) {
        radio_bus_unlock();
        sx_cap_close();
        return Followed::kFailed;
    }
    bool ok = pins_write(c, kPinsSigns);
    sx_cap_start(kMisoPin, c->busy_pin, SX_SIGN_PHOTOS);
    st->signs++;

    const int64_t t0 = esp_timer_get_time();
    int64_t peek = t0 + kPeekUs;
    int64_t alive = t0;
    bool lost = false;
    bool gone = false;
    int blocks = 0;
    int under = 0;
    while (ok && !s_stop && !lost && !gone) {
        vTaskDelay(pdMS_TO_TICKS(5));
        const int64_t now = esp_timer_get_time();
        while (!gone) {
            const uint8_t *p = sx_cap_next(&lost);
            if (!p) {
                break;
            }
            alive = now;
            const int64_t a = esp_timer_get_time();
            const size_t n = sx_sign_block(s_dsp, p, SX_CAP_BLOCK, s_audio, sizeof s_audio / sizeof *s_audio);
            st->dsp_us += (uint32_t)(esp_timer_get_time() - a);
            sx_cap_done();
            if (++blocks == kGoneBlocks) {
                blocks = 0;
                under = sx_sign_power(s_dsp) < kGoneShare ? under + 1 : 0;
                gone = under == 2;
            }
            if (n) {
                deliver(s_audio, n, gone ? quiet : level);
            }
        }
        if (now - alive > 100000) {
            ok = false; /* the DMA stopped */
        } else if (!gone && now >= peek) {
            /* The photographs go on: the samples keep their count. Only the
             * level is read, as quickly as it goes: this is heard. */
            peek = now + kPeekUs;
            st->peeks++;
            const int64_t a = esp_timer_get_time();
            ok = pins_write(c, was);
            const float at = sx1262_read_rssi_locked(c);
            radio_bus_unlock();
            radio_bus_lock();
            ok = pins_write(c, kPinsSigns) && ok;
            level = isnan(at) ? level : at;
            st->peek_us = std::max(st->peek_us, (uint32_t)(esp_timer_get_time() - a));
        }
    }
    sx_cap_stop();
    const bool back = pins_back(c, was);
    radio_bus_unlock();
    sx_cap_close();
    st->signs_ms += (uint32_t)((esp_timer_get_time() - t0) / 1000);
    if (!ok || !back) {
        st->failed++;
        return Followed::kFailed;
    }
    if (lost) {
        st->lost++;
        return Followed::kLost;
    }
    return Followed::kDone;
}

/* A carrier is on the channel: by its signs, or on the filter's edge when a
 * neighbour is stronger. Leaves the chip as listen() wants it. */
static bool follow_best(Sx126xContext *c, int offset, float centre, float edge, float floor, float quiet, RxStats *st)
{
    board_lora_lend_lock();
    const float wide = signs_tune_locked(c);
    board_lora_lend_unlock();
    if (isnan(wide)) {
        st->failed++;
        return false;
    }
    const bool alone = wide < sx_fm_sum_db(centre, floor + kWiderDb) + kNeighbourDb;
    ESP_LOGD(TAG, "level %.1f dBm in the wide filter: %s", (double)wide, alone ? "signs" : "a neighbour, edge");
    const Followed how = alone ? follow_signs(c, centre, quiet, st) : Followed::kLost;
    if (how == Followed::kFailed) {
        return false;
    }
    board_lora_lend_lock();
    bool ok = rx_narrow_locked(c);
    if (ok && !alone) {
        ok = !isnan(look_locked(c, offset));
    }
    board_lora_lend_unlock();
    if (!ok) {
        st->failed++;
        return false;
    }
    return alone || follow(c, centre, std::max(centre - edge, 0.0f), floor, quiet, st);
}

/* Until told to stop, or the bus fails. */
static bool listen(Sx126xContext *c, RxStats *st)
{
    static const int16_t silence[kIdleSamples] = {};
    sx_fm_floor_t floor = {};
    float quiet = 0.0f; /* dBm; none yet */
    int64_t next = esp_timer_get_time();
    while (!s_stop) {
        board_lora_lend_lock();
        float centre = look_locked(c, 0);
        int offset = 0;
        float edge = 0.0f;
        const bool busy = !isnan(centre) && sx_fm_busy(&floor, centre);
        if (busy) {
            /* That look may have caught the carrier rising. */
            centre = look_locked(c, 0);
            float at[SX_FM_PROBES];
            for (int i = 0; i < SX_FM_PROBES; i++) {
                at[i] = look_locked(c, SX_FM_PROBE_HZ(i));
            }
            offset = isnan(centre) ? 0 : sx_fm_pick(centre, at, floor.floor);
            if (!offset) {
                ESP_LOGD(TAG, "no carrier: %.1f dBm, floor %.1f, edge %.1f %.1f %.1f %.1f %.1f %.1f %.1f", (double)centre,
                    (double)floor.floor, (double)at[0], (double)at[1], (double)at[2], (double)at[3], (double)at[4],
                    (double)at[5], (double)at[6]);
            }
            if (offset) {
                edge = look_locked(c, offset);
            }
        }
        board_lora_lend_unlock();
        if (isnan(centre) || isnan(edge)) {
            st->failed++;
            return false;
        }
        if (offset) {
            st->calls++;
            ESP_LOGD(TAG, "carrier %.1f dBm, floor %.1f, tuned %+d Hz: %.1f dBm", (double)centre,
                (double)floor.floor, offset, (double)edge);
            /* The speaker's clock ran on while the edge was probed. */
            for (; next < esp_timer_get_time(); next += kIdleUs) {
                deliver(silence, kIdleSamples, centre);
            }
            /* A carrier can come before the first quiet level. */
            if (!follow_best(c, offset, centre, edge, floor.floor, quiet < 0.0f ? quiet : floor.floor, st)) {
                return false;
            }
            next = esp_timer_get_time();
            continue;
        }
        if (busy) {
            st->rejected++;
            sx_fm_rejected(&floor, centre);
        }
        /* The app's squelch learns its own floor from this and opens on a
         * jump: the level rises no faster than it follows. */
        quiet = quiet < 0.0f ? std::min(floor.floor, quiet + kQuietRise) : floor.floor;
        /* The speaker's clock runs on: what the probing took is owed too. */
        do {
            deliver(silence, kIdleSamples, quiet);
            next += kIdleUs;
        } while (next < esp_timer_get_time());
        const int64_t left = next - esp_timer_get_time();
        vTaskDelay(std::max<TickType_t>(pdMS_TO_TICKS(left / 1000), 1));
    }
    return true;
}

static void rx_task(void *)
{
    if (!board_lora_lend_take(&s_stop)) {
        ESP_LOGW(TAG, "the SX1262 could not be borrowed");
        s_on = false;
        s_task = nullptr;
        vTaskDeleteWithCaps(nullptr);
        return;
    }
    Sx126xContext *c = sx1262_chip();
    int failed = 0;
    while (c && !s_stop && failed < kSetupTries) {
        board_lora_lend_lock();
        const bool ready = rx_narrow_locked(c);
        board_lora_lend_unlock();
        const int64_t t0 = esp_timer_get_time();
        RxStats st = {};
        const bool ok = ready && listen(c, &st);
        const int64_t ms = (esp_timer_get_time() - t0) / 1000;
        ESP_LOGI(TAG,
            "RX %lu Hz %lld ms: %lu carriers, %lu rejected, %lu failed; I/Q %lu in %lu ms, %lu overrun, %lu reads "
            "(%lu us), DSP %lu ms; edge %lu readings, %lu late%s",
            (unsigned long)s_hz, (long long)ms, (unsigned long)st.calls, (unsigned long)st.rejected,
            (unsigned long)st.failed, (unsigned long)st.signs, (unsigned long)st.signs_ms, (unsigned long)st.lost,
            (unsigned long)st.peeks, (unsigned long)st.peek_us, (unsigned long)(st.dsp_us / 1000),
            (unsigned long)st.reads, (unsigned long)st.late,
            ready ? "" : ", setup failed");
        if (ok) {
            continue; /* told to stop */
        }
        s_restarts = s_restarts + 1;
        failed = ms > 1000 ? 1 : failed + 1;
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    if (c) {
        board_lora_lend_lock();
        sx126x_set_standby(c, SX126X_STANDBY_CFG_XOSC);
        board_lora_lend_unlock();
    }
    board_lora_lend_give();
    s_rssi = -127.0f;
    s_on = false;
    s_task = nullptr;
    vTaskDeleteWithCaps(nullptr);
}

bool board_sx1262_fm_rx_start(uint32_t frequency_hz, board_lora_fm_sink sink, void *ctx)
{
    board_sx1262_fm_rx_stop();
    if (s_task || !sink || board_lora_kind() != BOARD_LORA_SX1262 || !sx1262_spi_ready()) {
        return false;
    }
    s_hz = frequency_hz;
    s_sink = sink;
    s_ctx = ctx;
    s_restarts = 0;
    s_rssi = -127.0f;
    s_stop = false;
    s_on = true;
    /* Core 1, away from LVGL and the app's audio. The stack in PSRAM: a plain
     * xTaskCreate can put it in LP RAM, where a read takes ~470 us instead of
     * ~80 (measured on V1). Priority 10, or the readings come unevenly. */
    if (xTaskCreatePinnedToCoreWithCaps(rx_task, "sx1262_fm", 4096, nullptr, 10, &s_task, 1, MALLOC_CAP_SPIRAM) !=
        pdPASS) {
        s_task = nullptr;
        s_on = false;
        return false;
    }
    return true;
}

void board_sx1262_fm_rx_stop(void)
{
    if (!s_task) {
        return;
    }
    s_stop = true;
    for (int i = 0; i < 200 && s_task; i++) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

bool board_sx1262_fm_rx_running(void)
{
    return s_on;
}

float board_sx1262_fm_rx_rssi(void)
{
    return s_rssi;
}

uint32_t board_sx1262_fm_rx_restarts(void)
{
    return s_restarts;
}

/* ---- transmitting ------------------------------------------------------- */

static constexpr uint32_t kTxPeriodUs = SX_FM_TX_BITS * 10; /* bits of 10 us */
/* 60 ms kept ready: the caller's task shares its core with the microphone's
 * and, with the display busy, can be a few tens of ms late. */
static constexpr uint32_t kAhead = 1000;
static constexpr int kOfferEvery = 10;                /* passes of 1 ms */
/* A transmission nobody ends is a fault, not a long talk. */
static constexpr int64_t kHardLimitUs = 10ll * 60 * 1000000;
static constexpr int64_t kStuckUs = 100000;
/* A caller that stops feeding must not leave a carrier on the air. */
static constexpr uint32_t kDryMax = 500000 / kTxPeriodUs;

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
           sx126x_set_tx_params(c, dbm, SX126X_RAMP_40_US) == SX126X_STATUS_OK &&
           sx126x_set_tx_cw(c) == SX126X_STATUS_OK;
}

/* Fills the ring to kAhead with the caller's bits, as deviations. */
static void tx_fill(sx_fm_tx_t *dsp, board_walkie_tx_source src, void *ctx)
{
    uint8_t bits[64];
    for (;;) {
        const uint32_t have = sx1262_paced_queued();
        const uint32_t want = have < kAhead ? (kAhead - have) * SX_FM_TX_BITS / 8 : 0;
        if (!want) {
            return;
        }
        const size_t n = std::min<size_t>(want, sizeof bits);
        src(bits, n, ctx);
        for (size_t i = 0; i < n; i++) {
            int16_t out[2];
            const size_t k = sx_fm_tx(dsp, bits[i], out);
            for (size_t j = 0; j < k; j++) {
                sx1262_paced_put(out[j]);
            }
        }
    }
}

/* Feeds the ring until the caller ends it, then lets it run out. */
static bool tx_run(Sx126xContext *c, uint32_t word, sx_fm_tx_t *dsp, board_walkie_tx_source src, void *ctx,
    const volatile bool *keep, uint32_t *low)
{
    const int64_t t0 = esp_timer_get_time();
    sx1262_paced_stats_t st = {};
    int pass = 0;
    int64_t alive = t0;
    while (*keep || sx1262_paced_queued()) {
        vTaskDelay(1);
        if (*keep) {
            *low = std::min(*low, sx1262_paced_queued());
            tx_fill(dsp, src, ctx);
        }
        const uint32_t done = st.done;
        sx1262_paced_stats(&st);
        const int64_t now = esp_timer_get_time();
        if (st.done != done || st.dry) {
            alive = now;
        }
        if (now - alive > kStuckUs || st.dry > kDryMax) {
            ESP_LOGE(TAG, "transmission cut: %s", st.dry ? "nothing to send" : "the chip stopped answering");
            return false;
        }
        if (now - t0 > kHardLimitUs) {
            ESP_LOGE(TAG, "transmission cut at the hard limit");
            return true;
        }
        if (++pass % kOfferEvery == 0) {
            offer_radio(c, true, word);
        }
    }
    return true;
}

bool board_sx1262_fm_tx(uint32_t frequency_hz, int dbm, board_walkie_tx_source src, void *ctx, volatile bool *keep,
    board_walkie_tx_stats_t *stats)
{
    static EXT_RAM_BSS_ATTR sx_fm_tx_t s_dsp;
    if (!sx1262_spi_ready() || !board_lora_lend_take(nullptr)) {
        ESP_LOGW(TAG, "the SX1262 could not be taken");
        return false;
    }
    Sx126xContext *c = sx1262_chip();
    const uint32_t word = sx1262_freq_word(frequency_hz);
    sx_fm_tx_init(&s_dsp);
    tx_fill(&s_dsp, src, ctx);

    const int power = std::clamp(dbm, -9, 22);
    uint32_t low = kAhead;
    sx1262_paced_stats_t st = {};
    board_lora_lend_lock();
    const int64_t t0 = esp_timer_get_time();
    const sx1262_paced_cfg_t pace = {
        .period_us = kTxPeriodUs, .busy_pin = c ? (int)c->busy_pin : -1, .send = true, .word = word};
    bool ok = c && tx_setup_locked(c, frequency_hz, (int8_t)power) && sx1262_set_freq_locked(c, word) &&
              sx1262_paced_start(&pace);
    if (ok) {
        ok = tx_run(c, word, &s_dsp, src, ctx, keep, &low);
        sx1262_paced_stats(&st);
    }
    sx1262_paced_stop();
    if (c) {
        sx126x_set_standby(c, SX126X_STANDBY_CFG_XOSC);
    }
    board_lora_lend_unlock();
    const uint32_t ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
    board_lora_lend_give();
    ESP_LOGI(TAG, "TX %d dBm: ok=%d %lu ms, ring low %lu, %lu starved, %lu late", power, ok, (unsigned long)ms,
        (unsigned long)low, (unsigned long)st.starved, (unsigned long)st.late);
    if (stats) {
        *stats = {};
        stats->packets = 1;
        stats->min_level = low * SX_FM_TX_BITS / 8;
        stats->air_ms = ms;
    }
    return ok;
}
