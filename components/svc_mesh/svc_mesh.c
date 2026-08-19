#include "svc_mesh.h"

#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mesh_config.h"
#include "mesh_packet.h"
#include "mesh_phy.h"
#include "mesh_presets.h"
#include "mesh_router.h"
#include "os_svc.h"

static const char *TAG = "svc_mesh";

#define POLL_MS 500

/* Meshtastic's own RF constants, and neither is ours to choose.
 *
 * 0x2B is the LoRa sync word every Meshtastic node uses -- NOT LoRaWAN's 0x34,
 * and not the SX126x default of 0x12. The Semtech driver expands the byte into
 * the two register nibbles exactly as RadioLib does, which is what the stock
 * firmware calls, so this passes through unchanged. A wrong sync word is not a
 * degraded link: it is silence. */
#define MESH_SYNC_WORD   0x2B
#define MESH_PREAMBLE    16

static SemaphoreHandle_t s_lock;
static TaskHandle_t      s_task;
static bool              s_configured;
static mesh_router_t     s_router;
static mesh_radio_cfg_t  s_radio;
static char              s_preset[24];
static const char       *s_radio_name = "none";
static bool              s_want_reconfigure;

static uint32_t s_heard, s_malformed;
static int      s_last_rssi;
static float    s_last_snr;
static int64_t  s_last_heard_us;

static void lock(void)   { if (s_lock) xSemaphoreTake(s_lock, portMAX_DELAY); }
static void unlock(void) { if (s_lock) xSemaphoreGive(s_lock); }

/* --- what arrives off the air --------------------------------------------- */

static void on_rx(const uint8_t *buf, size_t len, int rssi, float snr, void *user)
{
    (void)user;
    mesh_header_t h;

    lock();
    s_last_rssi = rssi;
    s_last_snr = snr;
    s_last_heard_us = esp_timer_get_time();

    /* A packet the radio decoded cleanly can still be somebody else's network,
     * or our own coding rate being wrong. Counted apart rather than dropped
     * quietly: the two counts side by side are the first real diagnostic this
     * radio has ever been able to offer. */
    if (!mesh_header_unpack(buf, len, &h)) {
        s_malformed++;
        unlock();
        return;
    }
    s_heard++;
    unlock();

    /* The router decides what this packet is to us -- ours, a repeat, or
     * something to relay. Relaying is not wired up yet; nothing transmits in
     * this tranche. */
    (void)mesh_router_rx(&s_router, &h);
}

/* --- tuning --------------------------------------------------------------- */

/* Resolve what Settings holds into what the radio is told. Returns false when
 * the configuration names a preset that no longer exists, which is a state a
 * firmware update can produce and which must not silently become LongFast. */
static bool build_radio_cfg(void)
{
    mesh_config_t cfg;
    if (!mesh_config_load(&cfg)) mesh_config_defaults(&cfg, 0);

    const mesh_preset_t *p = mesh_preset_by_name(cfg.preset);
    if (!p) {
        ESP_LOGW(TAG, "unknown preset '%s'", cfg.preset);
        return false;
    }

    /* Through the shared resolver, so the frequency this tunes to is the one
     * Settings draws. See mesh_preset_slot() for the gap it still carries. */
    const uint8_t slot = mesh_preset_slot(p);

    s_radio.freq_hz        = mesh_preset_freq_hz(p->bandwidth_hz, slot);
    s_radio.bandwidth_hz   = p->bandwidth_hz;
    s_radio.spread_factor  = p->spread_factor;
    s_radio.coding_rate    = p->coding_rate;
    s_radio.preamble_len   = MESH_PREAMBLE;
    s_radio.sync_word      = MESH_SYNC_WORD;
    s_radio.boosted_rx_gain = true;
    s_radio.tx_power_dbm   = mesh_phy()->max_power_dbm();
    snprintf(s_preset, sizeof s_preset, "%s", p->name);

    mesh_router_init(&s_router, cfg.node_num, cfg.role);
    return true;
}

static void radio_down(void)
{
    if (!s_configured) return;
    s_configured = false;
    s_radio_name = "none";
    ESP_LOGI(TAG, "radio off");
}

static bool radio_up(void)
{
    if (!build_radio_cfg()) return false;

    mesh_phy()->set_rx_handler(on_rx, NULL);
    if (!mesh_phy()->configure(&s_radio)) {
        ESP_LOGW(TAG, "radio would not configure");
        return false;
    }
    s_configured = true;
    /* Named from what came up rather than from the schematic. */
    s_radio_name = "SX1262";

    /* Once, and only after the deepest call this task makes has been made:
     * what is actually left. A margin printed at boot is what stops the number
     * above from drifting back to a guess. */
    static bool reported;
    if (!reported) {
        reported = true;
        ESP_LOGI(TAG, "stack headroom after configure: %u bytes",
                 (unsigned)(uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t)));
    }
    ESP_LOGI(TAG, "listening: %s, %lu Hz, BW %lu, SF%u, CR4/%u",
             s_preset, (unsigned long)s_radio.freq_hz,
             (unsigned long)s_radio.bandwidth_hz,
             s_radio.spread_factor, s_radio.coding_rate);
    return true;
}

/* --- the supervisor ------------------------------------------------------- */

static bool should_run(void)
{
    return !os_airplane() && os_radio_on(OS_RADIO_MESH);
}

static void mesh_task(void *arg)
{
    (void)arg;
    for (;;) {
        const bool want = should_run();

        if (want && (!s_configured || s_want_reconfigure)) {
            s_want_reconfigure = false;
            radio_up();
        } else if (!want && s_configured) {
            radio_down();
        }
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
    }
}

void svc_mesh_start(void)
{
    if (s_task) return;
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    /* EIGHT KILOBYTES, AND THE ARITHMETIC IS WHY.
     *
     * 4096 crashed on the first boot that reached it -- "Stack protection
     * fault ... in task mesh", the stack pointer 1076 bytes below its own
     * floor. build_radio_cfg() holds a mesh_config_t (1080 bytes) and calls
     * mesh_config_load(), which puts CONFIG_TEXT_MAX -- 4096 -- on the stack
     * and then calls mesh_config_parse() with another 256. That is 5432 before
     * anything FreeRTOS or the logger wants, on a 4096-byte stack.
     *
     * -Wframe-larger-than would not have caught it: no single frame here is
     * large, the depth is. What catches it is knowing what the callee costs,
     * which is why the number is written down rather than rounded up until it
     * stopped crashing. */
    xTaskCreate(mesh_task, "mesh", 8192, NULL, 4, &s_task);
}

void svc_mesh_stop(void) { radio_down(); }

bool svc_mesh_running(void) { return s_configured; }

void svc_mesh_reconfigure(void) { s_want_reconfigure = true; }

void svc_mesh_stats(svc_mesh_stats_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof *out);
    lock();
    out->radio = s_radio_name;
    out->configured = s_configured;
    snprintf(out->preset, sizeof out->preset, "%s", s_preset);
    out->freq_hz       = s_radio.freq_hz;
    out->bandwidth_hz  = s_radio.bandwidth_hz;
    out->spread_factor = s_radio.spread_factor;
    out->coding_rate   = s_radio.coding_rate;
    out->tx_power_dbm  = s_radio.tx_power_dbm;
    out->heard         = s_heard;
    out->malformed     = s_malformed;
    out->last_rssi     = s_last_rssi;
    out->last_snr      = s_last_snr;
    out->last_heard_us = s_last_heard_us;
    unlock();
    out->airtime_ms = mesh_phy()->airtime_ms();
}
