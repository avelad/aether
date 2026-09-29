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
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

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
 * packet this modem can produce. */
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
#define DUTY_LIMIT_MS 360000u

static uint32_t s_bucket_ms[DUTY_BUCKETS];
static int64_t  s_bucket_epoch_min = -1;
static int      s_bucket_head;
/* The mesh task charges the budget and Settings reads it once a second from
 * the LVGL task. Reading also rolls the ring forward, so both paths write. */
static portMUX_TYPE s_duty_lock = portMUX_INITIALIZER_UNLOCKED;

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

/* --- the receive task ----------------------------------------------------- */

static void rx_task(void *arg)
{
    (void)arg;
    uint8_t buf[RX_MAX];
    for (;;) {
        board_lora_rx_info_t info = {0};
        size_t n = board_lora_receive(buf, sizeof buf, &info);
        if (info.activity_len && s_configured) {
            const board_lora_cfg_t radio = {
                .bandwidth_hz = s_cfg.bandwidth_hz,
                .spread_factor = s_cfg.spread_factor,
                .coding_rate = s_cfg.coding_rate,
                .preamble_len = s_cfg.preamble_len,
            };
            util_charge(board_lora_airtime_ms(&radio, info.activity_len));
        }
        if (n > 0 && s_rx_cb) {
            s_rx_cb(buf, n, info.rssi_dbm, info.snr_db, s_rx_user);
        }
        /* Polled rather than interrupt-driven, and deliberately so for now: the
         * radio's DIO1 is not wired to anything this layer can see, and 20 ms is
         * far below the shortest packet this modem can produce. When an
         * interrupt does arrive, only this loop changes. */
        vTaskDelay(pdMS_TO_TICKS(RX_POLL_MS));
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
    if (!s_rx_task) xTaskCreatePinnedToCore(rx_task, "mesh_rx", 6144, NULL,
                                            RX_TASK_PRIO, &s_rx_task, 1);
    return true;
}

static bool phy_send(const uint8_t *buf, size_t len)
{
    if (!s_configured || !buf || len == 0) return false;

    const uint32_t air = board_lora_airtime_ms(
        &(board_lora_cfg_t){
            .freq_hz = s_cfg.freq_hz, .bandwidth_hz = s_cfg.bandwidth_hz,
            .spread_factor = s_cfg.spread_factor, .coding_rate = s_cfg.coding_rate,
            .preamble_len = s_cfg.preamble_len,
        }, len);

    if (duty_spent_ms() + air > DUTY_LIMIT_MS) {
        ESP_LOGW(TAG, "duty cycle spent: %lu of %lu ms this hour, packet needs %lu",
                 (unsigned long)duty_spent_ms(), (unsigned long)DUTY_LIMIT_MS,
                 (unsigned long)air);
        return false;
    }

    /* Charged whether or not it succeeds. A transmit that timed out still put
     * energy into the air, and a budget that only counts successes is a budget
     * that drifts over the limit. */
    duty_charge(air);
    util_charge(air);
    return board_lora_send(buf, len, air + 1000u);
}

static void phy_set_rx_handler(mesh_phy_rx_cb_t fn, void *user)
{
    s_rx_user = user;
    s_rx_cb = fn;          /* last, so the task never sees a callback without its user */
}

static uint32_t phy_airtime_ms(void) { return duty_spent_ms(); }
static float phy_channel_utilization_pct(void) { return util_percent(); }
static float phy_air_util_tx_pct(void) { return (float)duty_spent_ms() / 36000.0f; }

static int8_t phy_max_power_dbm(void) { return board_lora_max_power_dbm(); }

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
