/*
 * mesh_phy_board — the real radio, behind the seam mesh_phy.h defines.
 *
 * Everything chip-specific is one layer down in board_lora_*; this file is the
 * policy that sits on top of it: the duty-cycle budget, the receive task, and
 * the translation between what the mesh asks for and what the radio is told.
 *
 * WHY A TASK LIVES HERE. mesh_phy_t has no poll: it hands packets up through a
 * callback, so somebody has to be waiting on the radio. Putting that task in
 * the implementation rather than in the service keeps the interface honest --
 * a fake PHY needs no task at all.
 */
#include "mesh_phy.h"

#include <string.h>

#include "board.h"
#include "mesh_presets.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_attr.h"

static const char *TAG = "mesh_phy";

/* A Meshtastic packet is at most 256 bytes on the wire. */
#define RX_MAX        256
/* BELOW THE UI, AND NOT BY ACCIDENT.
 *
 * This task ran at priority 5 while the LVGL task runs at 4, so a radio poll
 * pre-empted the screen fifty times a second -- and every packet added a
 * decrypt, a protobuf decode and a notification that takes the LVGL lock. The
 * symptom was the on-screen keyboard lagging behind a finger, anywhere in the
 * OS, which is a strange place to find a radio.
 *
 * The chip holds a received packet in its buffer until it is read and RX is
 * continuous, so a few milliseconds of latency costs nothing here. A keyboard
 * that stutters is felt immediately. 50 ms is still far below the shortest
 * packet this modem can produce. Since the radio interrupt, this cadence is
 * only the fallback for a board where the line cannot be attached. */
#define RX_POLL_MS    50
#define RX_TASK_PRIO  3

/* THE DUTY CYCLE IS A BUDGET, NOT A FORMALITY.
 *
 * 869.4-869.65 MHz permits 10% -- which is the whole reason SFNarrow sits there
 * and may ask for 27 dBm. Ten per cent of an hour is 360 seconds, and at SF12 a
 * single long packet is over two of them, so a node that ignores this can spend
 * its hour in a couple of minutes.
 *
 * Accounted in one-minute buckets over a rolling hour: cheap, and wrong by at
 * most a minute's worth at the edge, which is the right side to be wrong on. */
#define DUTY_BUCKETS  60
#define DUTY_DEFAULT_LIMIT_MS 360000u

static uint32_t s_bucket_ms[DUTY_BUCKETS];
static int64_t  s_bucket_epoch_min = -1;
static int      s_bucket_head;
/* The mesh task charges the budget and Settings reads it once a second from
 * the LVGL task. Reading also rolls the ring forward, so both paths write. */
static portMUX_TYPE s_duty_lock = portMUX_INITIALIZER_UNLOCKED;
static uint32_t s_duty_limit_ms = DUTY_DEFAULT_LIMIT_MS;
static bool s_tx_region_enabled;

/* One-minute channel occupancy, including our TX, valid RX and modem-reported
 * CRC/header failures. Ten-second buckets decay without a wall-clock fix. */
#define UTIL_BUCKETS 6
static uint32_t s_util_ms[UTIL_BUCKETS];
static int64_t s_util_epoch_10s = -1;
static int s_util_head;
static portMUX_TYPE s_util_lock = portMUX_INITIALIZER_UNLOCKED;

static mesh_phy_rx_cb_t s_rx_cb;
static void            *s_rx_user;
static TaskHandle_t     s_rx_task;
static mesh_radio_cfg_t s_cfg;
static bool             s_configured;

static int64_t now_min(void) { return esp_timer_get_time() / 60000000; }

/* Roll the ring forward to now, clearing whatever it passes over. */
static void duty_advance(void)
{
    const int64_t m = now_min();
    if (s_bucket_epoch_min < 0) { s_bucket_epoch_min = m; return; }
    int64_t steps = m - s_bucket_epoch_min;
    if (steps <= 0) return;
    if (steps >= DUTY_BUCKETS) {
        memset(s_bucket_ms, 0, sizeof s_bucket_ms);
        s_bucket_head = 0;
    } else {
        for (int64_t i = 0; i < steps; i++) {
            s_bucket_head = (s_bucket_head + 1) % DUTY_BUCKETS;
            s_bucket_ms[s_bucket_head] = 0;
        }
    }
    s_bucket_epoch_min = m;
}

static uint32_t duty_spent_ms(void)
{
    uint32_t sum = 0;
    portENTER_CRITICAL(&s_duty_lock);
    duty_advance();
    for (int i = 0; i < DUTY_BUCKETS; i++) sum += s_bucket_ms[i];
    portEXIT_CRITICAL(&s_duty_lock);
    return sum;
}

static void duty_charge(uint32_t ms)
{
    portENTER_CRITICAL(&s_duty_lock);
    duty_advance();
    s_bucket_ms[s_bucket_head] += ms;
    portEXIT_CRITICAL(&s_duty_lock);
}

static void util_advance_locked(void)
{
    const int64_t epoch = esp_timer_get_time() / 10000000LL;
    if (s_util_epoch_10s < 0) { s_util_epoch_10s = epoch; return; }
    const int64_t steps = epoch - s_util_epoch_10s;
    if (steps <= 0) return;
    if (steps >= UTIL_BUCKETS) {
        memset(s_util_ms, 0, sizeof s_util_ms);
        s_util_head = 0;
    } else {
        for (int64_t i = 0; i < steps; i++) {
            s_util_head = (s_util_head + 1) % UTIL_BUCKETS;
            s_util_ms[s_util_head] = 0;
        }
    }
    s_util_epoch_10s = epoch;
}

static void util_charge(uint32_t ms)
{
    portENTER_CRITICAL(&s_util_lock);
    util_advance_locked();
    s_util_ms[s_util_head] += ms;
    portEXIT_CRITICAL(&s_util_lock);
}

static float util_percent(void)
{
    uint32_t sum = 0;
    portENTER_CRITICAL(&s_util_lock);
    util_advance_locked();
    for (int i = 0; i < UTIL_BUCKETS; i++) sum += s_util_ms[i];
    portEXIT_CRITICAL(&s_util_lock);
    const float pct = (float)sum / 600.0f;
    return pct > 100.0f ? 100.0f : pct;
}

/* --- the radio task --------------------------------------------------------
 *
 * ONE TASK OWNS THE RADIO'S EVENTS. It sleeps until the radio's interrupt (or
 * a send request) wakes it, drains everything the chip has pending, and goes
 * back to sleep. It was a 50 ms receive poll plus a sender that polled every
 * 5 ms for TX_DONE while holding the radio and its shared SPI bus; now a quiet
 * channel costs one full check a second, and a packet is read when it lands.
 *
 * Sends come here too, as a request the caller waits on. Two tasks each
 * waiting on the radio was the alternative, and the interrupt can only wake
 * one of them: the sender would hold the radio waiting for a completion that
 * only the other could see. svc_mesh never sends from inside the receive
 * callback (it queues, and its own task transmits), so the caller waiting
 * here cannot be this task.
 *
 * Where the IRQ cannot be attached the same loop polls at the old cadence. */
#define FULL_CHECK_MS  1000   /* safety net for a lost edge; also the RX watchdog */
#define TX_POLL_MS     5      /* polling fallback only */
#define DRAIN_MAX      8      /* events per wake before yielding to the wait again */
/* A WAKE THAT FOUND NOTHING IS FOLLOWED BY A PAUSE, and that is for V1. Its
 * radio line comes through the XL9535, whose INT also falls for the touch
 * controller: measured on V1, 2026-10-12, a finger dragged across the screen
 * produced ~70 edges a second, each costing two expander reads on the same I2C
 * bus the touch controller is read on. The expander's INT stays low until it
 * is read, so NOT reading it for a while silences the storm: at most one pair
 * of reads per pause, and a radio event waits at most the pause -- the old
 * poll cadence -- only while somebody is touching. A send cuts the pause. */
#define QUIET_HOLDOFF_MS 50

static bool              s_irq;                 /* the line works; else poll */
static SemaphoreHandle_t s_tx_mutex;            /* one sender at a time */
static SemaphoreHandle_t s_tx_done;             /* worker -> sender */
static SemaphoreHandle_t s_tx_kick;             /* sender -> worker, cuts a pause */
static uint8_t           s_tx_buf[RX_MAX];
static size_t            s_tx_len;
static uint32_t          s_tx_timeout_ms;
static volatile bool     s_tx_requested;
static volatile bool     s_tx_ok;

static void IRAM_ATTR radio_irq(void *arg)
{
    (void)arg;
    BaseType_t woken = pdFALSE;
    if (s_rx_task) vTaskNotifyGiveFromISR(s_rx_task, &woken);
    portYIELD_FROM_ISR(woken);
}

static void tx_complete(bool ok)
{
    s_tx_ok = ok;
    xSemaphoreGive(s_tx_done);
}

static void rx_task(void *arg)
{
    (void)arg;
    uint8_t buf[RX_MAX];
    bool    tx_inflight = false;
    int64_t tx_deadline_us = 0;
    int64_t last_full_us = 0;

    s_irq = board_lora_irq_attach(radio_irq, NULL);
    for (;;) {
        TickType_t wait;
        if (s_irq) {
            int64_t ms = FULL_CHECK_MS;
            if (tx_inflight) {
                const int64_t left = (tx_deadline_us - esp_timer_get_time()) / 1000;
                if (left < ms) ms = left > 0 ? left : 0;
            }
            wait = pdMS_TO_TICKS(ms);
        } else {
            wait = pdMS_TO_TICKS(tx_inflight ? TX_POLL_MS : RX_POLL_MS);
        }
        ulTaskNotifyTake(pdTRUE, wait);

        if (s_tx_requested && !tx_inflight) {
            s_tx_requested = false;
            if (board_lora_tx_start(s_tx_buf, s_tx_len, s_tx_timeout_ms)) {
                tx_inflight = true;
                /* The board's own deadline is timeout + 500 ms; ours trails it,
                 * for a transmit the board abandoned without reporting. */
                tx_deadline_us = esp_timer_get_time() +
                                 ((int64_t)s_tx_timeout_ms + 1000) * 1000;
            } else {
                tx_complete(false);
            }
        }

        const int64_t now = esp_timer_get_time();
        bool full = !s_irq || now - last_full_us >= (int64_t)FULL_CHECK_MS * 1000;
        if (full) last_full_us = now;

        bool quiet = !full;
        for (int i = 0; i < DRAIN_MAX; i++) {
            board_lora_rx_info_t info = {0};
            board_lora_tx_t tx = BOARD_LORA_TX_NONE;
            const size_t n = board_lora_service(buf, sizeof buf, &info, &tx, full);
            full = false;
            if (info.activity_len && s_configured) {
                const board_lora_cfg_t radio = {
                    .bandwidth_hz = s_cfg.bandwidth_hz,
                    .spread_factor = s_cfg.spread_factor,
                    .coding_rate = s_cfg.coding_rate,
                    .preamble_len = s_cfg.preamble_len,
                };
                util_charge(board_lora_airtime_ms(&radio, info.activity_len));
            }
            if (n > 0 && s_rx_cb) s_rx_cb(buf, n, info.rssi_dbm, info.snr_db, s_rx_user);
            if (tx == BOARD_LORA_TX_DONE || tx == BOARD_LORA_TX_FAILED) {
                if (tx_inflight) tx_complete(tx == BOARD_LORA_TX_DONE);
                tx_inflight = false;
            }
            if (n == 0 && !info.activity_len &&
                (tx == BOARD_LORA_TX_NONE || tx == BOARD_LORA_TX_PENDING)) break;
            quiet = false;
        }

        if (tx_inflight && esp_timer_get_time() > tx_deadline_us) {
            /* Reconfigured or put to sleep under it: no outcome is coming. */
            ESP_LOGW(TAG, "transmit abandoned with no outcome");
            tx_inflight = false;
            tx_complete(false);
        }
        if (s_irq && quiet) xSemaphoreTake(s_tx_kick, pdMS_TO_TICKS(QUIET_HOLDOFF_MS));
    }
}

/* --- the interface -------------------------------------------------------- */

static bool phy_configure(const mesh_radio_cfg_t *cfg)
{
    if (!cfg) return false;
    if (board_lora_start() == BOARD_LORA_NONE) {
        ESP_LOGW(TAG, "no LoRa radio available");
        return false;
    }
    const uint32_t region_limit = mesh_region_duty_limit_ms(cfg->region);
    if (!region_limit || !mesh_region_channel_fits(cfg->region, cfg->bandwidth_hz, cfg->freq_hz) ||
        !board_lora_supports_region(cfg->region) ||
        !board_lora_supports_frequency(cfg->freq_hz, cfg->bandwidth_hz) ||
        !board_lora_supports_bandwidth(cfg->freq_hz, cfg->bandwidth_hz)) {
        ESP_LOGW(TAG, "radio region %u is not supported by the fitted RF module", cfg->region);
        return false;
    }
    const mesh_region_t *region = mesh_region_by_code(cfg->region);
    if (!region) return false;

    const board_lora_cfg_t b = {
        .freq_hz      = cfg->freq_hz,
        .bandwidth_hz = cfg->bandwidth_hz,
        .spread_factor = cfg->spread_factor,
        .coding_rate  = cfg->coding_rate,
        .tx_power_dbm = cfg->tx_power_dbm,
        .preamble_len = cfg->preamble_len,
        .sync_word    = cfg->sync_word,
        .boosted_rx   = cfg->boosted_rx_gain,
    };
    if (!board_lora_configure(&b)) {
        ESP_LOGW(TAG, "LoRa configuration failed for fitted radio");
        return false;
    }

    s_cfg = *cfg;
    /* Keep the rolling buckets intact across profile changes. EU_868 and
     * EU_N_868 intentionally share this history because they share a subband. */
    portENTER_CRITICAL(&s_duty_lock);
    s_duty_limit_ms = region_limit;
    s_tx_region_enabled = !region->tx_requires_mitigation;
    portEXIT_CRITICAL(&s_duty_lock);
    portENTER_CRITICAL(&s_util_lock);
    memset(s_util_ms, 0, sizeof s_util_ms);
    s_util_epoch_10s = -1;
    s_util_head = 0;
    portEXIT_CRITICAL(&s_util_lock);
    s_configured = true;
    ESP_LOGI(TAG, "%lu Hz, BW %lu, SF%u, CR4/%u, %d dBm (asked %d), sync 0x%02X",
             (unsigned long)cfg->freq_hz, (unsigned long)cfg->bandwidth_hz,
             cfg->spread_factor, cfg->coding_rate,
             cfg->tx_power_dbm > board_lora_max_power_dbm()
                 ? board_lora_max_power_dbm() : cfg->tx_power_dbm,
             cfg->tx_power_dbm, cfg->sync_word);

    /* Started once and left running. Reconfiguring must not lose queued
     * receives -- mesh_phy.h asks for exactly that -- and tearing the task down
     * to build it again is how that promise gets broken. */
    /* 6144, not 4096: the handler this task calls decrypts into a 239-byte
     * scratch and builds an 88-byte mesh_msg_t on top of the 256-byte frame
     * buffer below, and ESP_LOG wants its own. Measured rather than guessed --
     * the supervisor task's 4096 was not enough for what IT called either. */
    if (!s_rx_task) {
        s_tx_mutex = xSemaphoreCreateMutex();
        s_tx_done = xSemaphoreCreateBinary();
        s_tx_kick = xSemaphoreCreateBinary();
        xTaskCreatePinnedToCore(rx_task, "mesh_rx", 6144, NULL,
                                RX_TASK_PRIO, &s_rx_task, 1);
    }
    return true;
}

static bool phy_send(const uint8_t *buf, size_t len)
{
    portENTER_CRITICAL(&s_duty_lock);
    const bool tx_allowed = s_tx_region_enabled;
    const uint32_t limit = s_duty_limit_ms;
    portEXIT_CRITICAL(&s_duty_lock);
    if (!s_configured || !tx_allowed || !buf || len == 0) return false;
    /* Lent to Espectro's sweep: the board would refuse it, and a refused frame
     * must not be charged to the hour's budget. */
    if (board_lora_lent()) return false;

    const uint32_t air = board_lora_airtime_ms(
        &(board_lora_cfg_t){
            .freq_hz = s_cfg.freq_hz, .bandwidth_hz = s_cfg.bandwidth_hz,
            .spread_factor = s_cfg.spread_factor, .coding_rate = s_cfg.coding_rate,
            .preamble_len = s_cfg.preamble_len,
        }, len);

    if (duty_spent_ms() + air > limit) {
        ESP_LOGW(TAG, "duty cycle spent: %lu of %lu ms this hour, packet needs %lu",
                 (unsigned long)duty_spent_ms(), (unsigned long)limit,
                 (unsigned long)air);
        return false;
    }

    /* Charged whether or not it succeeds. A transmit that timed out still put
     * energy into the air, and a budget that only counts successes is a budget
     * that drifts over the limit. */
    duty_charge(air);
    util_charge(air);

    /* Handed to the radio task, which starts it and reports the end. The frame
     * is copied, so a caller that gives up early leaves nothing dangling. */
    if (len > sizeof s_tx_buf || !s_rx_task) return false;
    xSemaphoreTake(s_tx_mutex, portMAX_DELAY);
    xSemaphoreTake(s_tx_done, 0);              /* a stale completion, if any */
    memcpy(s_tx_buf, buf, len);
    s_tx_len = len;
    s_tx_timeout_ms = air + 1000u;
    s_tx_requested = true;
    xSemaphoreGive(s_tx_kick);
    xTaskNotifyGive(s_rx_task);
    const bool done = xSemaphoreTake(s_tx_done, pdMS_TO_TICKS(air + 3000u)) == pdTRUE;
    const bool ok = done && s_tx_ok;
    if (!done) s_tx_requested = false;
    xSemaphoreGive(s_tx_mutex);
    return ok;
}

static void phy_set_rx_handler(mesh_phy_rx_cb_t fn, void *user)
{
    s_rx_user = user;
    s_rx_cb = fn;          /* last, so the task never sees a callback without its user */
}

static uint32_t phy_airtime_ms(void) { return duty_spent_ms(); }
static float phy_channel_utilization_pct(void) { return util_percent(); }
static float phy_air_util_tx_pct(void)
{
    portENTER_CRITICAL(&s_duty_lock);
    const uint32_t limit = s_duty_limit_ms;
    portEXIT_CRITICAL(&s_duty_lock);
    return limit ? (float)duty_spent_ms() * 100.0f / (float)limit : 0.0f;
}

static int8_t phy_max_power_dbm(void)
{
    return s_configured ? s_cfg.tx_power_dbm : board_lora_max_power_dbm();
}

static const mesh_phy_t PHY = {
    .configure      = phy_configure,
    .send           = phy_send,
    .set_rx_handler = phy_set_rx_handler,
    .airtime_ms     = phy_airtime_ms,
    .channel_utilization_pct = phy_channel_utilization_pct,
    .air_util_tx_pct = phy_air_util_tx_pct,
    .max_power_dbm  = phy_max_power_dbm,
};

const mesh_phy_t *mesh_phy(void) { return &PHY; }
