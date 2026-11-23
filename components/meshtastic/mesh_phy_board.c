/* IRQ-driven RX, CAD/TX scheduling and regional airtime accounting. All chip
 * commands live below the board seam; service result polling never owns SPI. */
#include "mesh_phy.h"

#include <string.h>

#include "board.h"
#include "mesh_presets.h"
#include "mesh_air_policy.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_attr.h"
#include "esp_random.h"

static const char *TAG = "mesh_phy";

/* A Meshtastic packet is at most 256 bytes on the wire. */
#define RX_MAX 256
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
#define RX_POLL_MS   50
#define RX_TASK_PRIO 3

/* THE DUTY CYCLE IS A BUDGET, NOT A FORMALITY.
 *
 * 869.4-869.65 MHz permits 10% -- which is the whole reason SFNarrow sits there
 * and may ask for 27 dBm. Ten per cent of an hour is 360 seconds, and at SF12 a
 * single long packet is over two of them, so a node that ignores this can spend
 * its hour in a couple of minutes.
 *
 * Accounted in one-minute buckets over a rolling hour: cheap, and wrong by at
 * most a minute's worth at the edge, which is the right side to be wrong on. */
#define DUTY_BUCKETS          60
#define DUTY_DEFAULT_LIMIT_MS 360000u

static uint32_t s_bucket_ms[DUTY_BUCKETS];
static int64_t s_bucket_epoch_min = -1;
static int s_bucket_head;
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
static void *s_rx_user;
static TaskHandle_t s_rx_task;
static mesh_radio_cfg_t s_cfg;
static bool s_configured;

static int64_t now_min(void)
{
    return esp_timer_get_time() / 60000000;
}

/* Roll the ring forward to now, clearing whatever it passes over. */
static void duty_advance(void)
{
    const int64_t m = now_min();
    if (s_bucket_epoch_min < 0) {
        s_bucket_epoch_min = m;
        return;
    }
    int64_t steps = m - s_bucket_epoch_min;
    if (steps <= 0) {
        return;
    }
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
    for (int i = 0; i < DUTY_BUCKETS; i++) {
        sum += s_bucket_ms[i];
    }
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
    if (s_util_epoch_10s < 0) {
        s_util_epoch_10s = epoch;
        return;
    }
    const int64_t steps = epoch - s_util_epoch_10s;
    if (steps <= 0) {
        return;
    }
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
    for (int i = 0; i < UTIL_BUCKETS; i++) {
        sum += s_util_ms[i];
    }
    portEXIT_CRITICAL(&s_util_lock);
    const float pct = (float)sum / 600.0f;
    return pct > 100.0f ? 100.0f : pct;
}

/* The IRQ-driven owner drains RX/TX events and advances the cooperative
 * scheduler. CAD/backoff never reserves SPI. The expander shares its IRQ with
 * touch on V1, so quiet wakes are rate-limited; submit cuts that pause. */
#define FULL_CHECK_MS    1000
#define TX_POLL_MS       5
#define DRAIN_MAX        8
#define QUIET_HOLDOFF_MS 50

static bool s_irq;                 /* the line works; else poll */
static SemaphoreHandle_t s_access_mutex, s_access_kick;
static mesh_access_t s_access;
static bool s_cancel_scan;
static bool s_polite = true;
static bool s_listen_only;
static SemaphoreHandle_t s_rx_gate;
static void phy_congestion_control(bool enabled)
{
    if (s_access_mutex) {
        xSemaphoreTake(s_access_mutex, portMAX_DELAY);
    }
    s_polite = enabled;
    if (s_access_mutex) {
        xSemaphoreGive(s_access_mutex);
    }
}
static uint32_t packet_airtime_ms(size_t len)
{
    return board_lora_airtime_ms(&(board_lora_cfg_t){.freq_hz = s_cfg.freq_hz,
                                     .bandwidth_hz = s_cfg.bandwidth_hz,
                                     .spread_factor = s_cfg.spread_factor,
                                     .coding_rate = s_cfg.coding_rate,
                                     .preamble_len = s_cfg.preamble_len},
        len);
}
static mesh_cad_result_t access_radio(void *ctx, const uint8_t *frame, size_t len, uint32_t timeout)
{
    (void)ctx;
    const board_lora_access_t result = board_lora_tx_access(frame, len, timeout);
    static bool reported;
    if (!reported && result == BOARD_LORA_ACCESS_STARTED) {
        reported = true;
        ESP_LOGI(TAG, "CAD clear: TX started (%u bytes)", (unsigned)len);
    }
    return (mesh_cad_result_t)result;
}
static bool access_routine(void *ctx)
{
    (void)ctx;
    return mesh_air_policy_polite(util_percent(), duty_spent_ms(), s_duty_limit_ms, s_polite);
}
static bool access_budget(void *ctx, uint32_t air)
{
    (void)ctx;
    return s_configured && s_tx_region_enabled && duty_spent_ms() + air <= s_duty_limit_ms;
}
static void access_charge(void *ctx, uint32_t air)
{
    (void)ctx;
    duty_charge(air);
    util_charge(air);
}
static void access_cancel(void *ctx)
{
    (void)ctx;
    board_lora_access_cancel();
}
static void access_cancel_later(void *ctx)
{
    (void)ctx;
    s_cancel_scan = true;
}
/* UI cancellation only marks state. The IRQ owner performs chip commands. */
static const mesh_access_ops_t CANCEL_OPS = {.cancel_cad = access_cancel_later};
static void access_flush_cancel(void)
{
    if (s_cancel_scan) {
        board_lora_access_cancel();
        s_cancel_scan = false;
    }
}
static const mesh_access_ops_t ACCESS_OPS = {.access = access_radio,
    .routine_allowed = access_routine,
    .budget = access_budget,
    .charge = access_charge,
    .cancel_cad = access_cancel};

static void IRAM_ATTR radio_irq(void *arg)
{
    (void)arg;
    BaseType_t woken = pdFALSE;
    if (s_rx_task) {
        vTaskNotifyGiveFromISR(s_rx_task, &woken);
    }
    portYIELD_FROM_ISR(woken);
}

static void rx_task(void *arg)
{
    (void)arg;
    uint8_t buf[RX_MAX];
    int64_t last_full_us = 0;
    s_irq = board_lora_irq_attach(radio_irq, NULL);
    for (;;) {
        xSemaphoreTake(s_access_mutex, portMAX_DELAY);
        bool pending = false;
        for (unsigned i = 0; i < MESH_ACCESS_SLOTS; i++) {
            if (s_access.jobs[i].state > MESH_ACCESS_FREE && s_access.jobs[i].state < MESH_ACCESS_SENT) {
                pending = true;
            }
        }
        const uint32_t wait = mesh_access_wait_ms(
            &s_access, (uint64_t)esp_timer_get_time() / 1000u, s_irq ? FULL_CHECK_MS : RX_POLL_MS, s_irq);
        xSemaphoreGive(s_access_mutex);
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait));
        xSemaphoreTake(s_rx_gate, portMAX_DELAY);
        const int64_t now = esp_timer_get_time();
        bool full = !s_irq || now - last_full_us >= (int64_t)FULL_CHECK_MS * 1000;
        if (full) {
            last_full_us = now;
        }
        bool quiet = !full;
        for (int i = 0; i < DRAIN_MAX; i++) {
            board_lora_rx_info_t info = {0};
            board_lora_tx_t tx = BOARD_LORA_TX_NONE;
            const size_t n = board_lora_service(buf, sizeof buf, &info, &tx, full);
            full = false;
            if (info.activity_len && s_configured) {
                util_charge(packet_airtime_ms(info.activity_len));
            }
            if (tx == BOARD_LORA_TX_DONE || tx == BOARD_LORA_TX_FAILED) {
                xSemaphoreTake(s_access_mutex, portMAX_DELAY);
                mesh_access_complete(&s_access, tx == BOARD_LORA_TX_DONE);
                xSemaphoreGive(s_access_mutex);
            }
            if (n || info.activity_len || tx == BOARD_LORA_TX_DONE || tx == BOARD_LORA_TX_FAILED) {
                quiet = false;
            }
            if (n > 0 && s_rx_cb) {
                s_rx_cb(buf, n, info.rssi_dbm, info.snr_db, info.agc_step, s_rx_user);
            }
            if (!n && !info.activity_len && (tx == BOARD_LORA_TX_NONE || tx == BOARD_LORA_TX_PENDING)) {
                break;
            }
        }
        xSemaphoreTake(s_access_mutex, portMAX_DELAY);
        access_flush_cancel();
        if (!s_listen_only) {
            mesh_access_tick(&s_access, &ACCESS_OPS, (uint64_t)now / 1000u, util_percent(),
                mesh_access_slot_ms(s_cfg.spread_factor, s_cfg.bandwidth_hz, s_cfg.freq_hz >= 2400000000u),
                esp_random());
        }
        xSemaphoreGive(s_access_mutex);
        xSemaphoreGive(s_rx_gate);
        if (s_irq && quiet && !pending) {
            xSemaphoreTake(s_access_kick, pdMS_TO_TICKS(QUIET_HOLDOFF_MS));
        }
    }
}

/* --- the interface -------------------------------------------------------- */

static bool phy_configure_inner(const mesh_radio_cfg_t *cfg)
{
    if (!cfg) {
        return false;
    }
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
    if (!region) {
        return false;
    }

    const board_lora_cfg_t b = {
        .freq_hz = cfg->freq_hz,
        .bandwidth_hz = cfg->bandwidth_hz,
        .spread_factor = cfg->spread_factor,
        .coding_rate = cfg->coding_rate,
        .tx_power_dbm = cfg->tx_power_dbm,
        .preamble_len = cfg->preamble_len,
        .sync_word = cfg->sync_word,
        .boosted_rx = cfg->boosted_rx_gain,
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
    ESP_LOGI(TAG, "%lu Hz, BW %lu, SF%u, CR4/%u, %d dBm (asked %d), sync 0x%02X", (unsigned long)cfg->freq_hz,
        (unsigned long)cfg->bandwidth_hz, cfg->spread_factor, cfg->coding_rate,
        cfg->tx_power_dbm > board_lora_max_power_dbm() ? board_lora_max_power_dbm() : cfg->tx_power_dbm,
        cfg->tx_power_dbm, cfg->sync_word);

    /* Started once and left running. Reconfiguring must not lose queued
     * receives -- mesh_phy.h asks for exactly that -- and tearing the task down
     * to build it again is how that promise gets broken. */
    /* 6144, not 4096: the handler this task calls decrypts into a 239-byte
     * scratch and builds an 88-byte mesh_msg_t on top of the 256-byte frame
     * buffer below, and ESP_LOG wants its own. Measured rather than guessed --
     * the supervisor task's 4096 was not enough for what IT called either. */
    if (!s_rx_task) {
        xTaskCreatePinnedToCore(rx_task, "mesh_rx", 6144, NULL, RX_TASK_PRIO, &s_rx_task, 1);
    }
    return true;
}

/* Serialize retunes with draining and callbacks: an old-frequency frame must
 * finish before configure returns and discovery opens its next receive window. */
static bool phy_configure(const mesh_radio_cfg_t *cfg)
{
    if (!s_rx_gate) {
        s_rx_gate = xSemaphoreCreateMutex();
    }
    if (!s_access_mutex) {
        s_access_mutex = xSemaphoreCreateMutex();
        if (s_access_mutex) {
            mesh_access_init(&s_access);
        }
    }
    if (!s_access_kick) {
        s_access_kick = xSemaphoreCreateBinary();
    }
    if (!s_rx_gate || !s_access_mutex || !s_access_kick) {
        return false;
    }
    xSemaphoreTake(s_rx_gate, portMAX_DELAY);
    const bool ok = phy_configure_inner(cfg);
    xSemaphoreGive(s_rx_gate);
    return ok;
}
static void phy_listen_only(bool enabled)
{
    if (!s_access_mutex) {
        s_listen_only = enabled;
        return;
    }
    xSemaphoreTake(s_access_mutex, portMAX_DELAY);
    s_listen_only = enabled;
    if (enabled) {
        mesh_access_cancel(&s_access, &CANCEL_OPS);
    }
    xSemaphoreGive(s_access_mutex);
    if (s_rx_task) {
        xSemaphoreGive(s_access_kick);
        xTaskNotifyGive(s_rx_task);
    }
}

static bool phy_submit(uint32_t token, const uint8_t *buf, size_t len, uint8_t priority)
{
    if (!s_configured || !s_rx_task || !buf || !len || len > MESH_ACCESS_BYTES) {
        return false;
    }
    xSemaphoreTake(s_access_mutex, portMAX_DELAY);
    const bool ok = !s_listen_only && mesh_access_submit(&s_access, token, buf, len, priority,
                                          packet_airtime_ms(len), (uint64_t)esp_timer_get_time() / 1000u);
    xSemaphoreGive(s_access_mutex);
    if (ok) {
        xSemaphoreGive(s_access_kick);
        xTaskNotifyGive(s_rx_task);
    }
    return ok;
}
static bool phy_result(uint32_t token, mesh_access_job_t *out, bool consume)
{
    if (!s_access_mutex) {
        return false;
    }
    xSemaphoreTake(s_access_mutex, portMAX_DELAY);
    const bool ok = mesh_access_result(&s_access, token, out, consume);
    xSemaphoreGive(s_access_mutex);
    return ok;
}
static bool phy_withdraw(uint32_t token)
{
    if (!s_access_mutex) {
        return false;
    }
    xSemaphoreTake(s_access_mutex, portMAX_DELAY);
    const bool ok = mesh_access_withdraw(&s_access, &CANCEL_OPS, token);
    xSemaphoreGive(s_access_mutex);
    if (ok) {
        xSemaphoreGive(s_access_kick);
        xTaskNotifyGive(s_rx_task);
    }
    return ok;
}
static void phy_cancel(void)
{
    if (!s_access_mutex) {
        return;
    }
    xSemaphoreTake(s_access_mutex, portMAX_DELAY);
    mesh_access_cancel(&s_access, &CANCEL_OPS);
    xSemaphoreGive(s_access_mutex);
    xSemaphoreGive(s_access_kick);
    xTaskNotifyGive(s_rx_task);
}
static bool phy_send(const uint8_t *buf, size_t len)
{
    const uint32_t token = UINT32_MAX;
    if (!phy_submit(token, buf, len, 2)) {
        return false;
    }
    mesh_access_job_t out;
    while (phy_result(token, &out, true)) {
        if (out.state >= MESH_ACCESS_SENT) {
            return out.state == MESH_ACCESS_SENT;
        }
        vTaskDelay(pdMS_TO_TICKS(TX_POLL_MS));
    }
    return false;
}

static void phy_set_rx_handler(mesh_phy_rx_cb_t fn, void *user)
{
    s_rx_user = user;
    s_rx_cb = fn;          /* last, so the task never sees a callback without its user */
}

static uint32_t phy_airtime_ms(void)
{
    return duty_spent_ms();
}
static float phy_channel_utilization_pct(void)
{
    return util_percent();
}
static float phy_air_util_tx_pct(void)
{
    return (float)duty_spent_ms() / 36000.0f;
}

static int8_t phy_max_power_dbm(void)
{
    return s_configured ? s_cfg.tx_power_dbm : board_lora_max_power_dbm();
}

static const mesh_phy_t PHY = {
    .configure = phy_configure,
    .send = phy_send,
    .submit = phy_submit,
    .result = phy_result,
    .cancel = phy_cancel,
    .packet_airtime_ms = packet_airtime_ms,
    .withdraw = phy_withdraw,
    .congestion_control = phy_congestion_control,
    .set_rx_handler = phy_set_rx_handler,
    .listen_only = phy_listen_only,
    .airtime_ms = phy_airtime_ms,
    .channel_utilization_pct = phy_channel_utilization_pct,
    .air_util_tx_pct = phy_air_util_tx_pct,
    .max_power_dbm = phy_max_power_dbm,
};

const mesh_phy_t *mesh_phy(void)
{
    return &PHY;
}
