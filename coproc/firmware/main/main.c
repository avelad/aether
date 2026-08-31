/* Aether's co-processor firmware.
 *
 * What it is for, eventually: the Remote ID sniffer -- promiscuous Wi-Fi and
 * BLE capture, the OpenDroneID container located and forwarded to the P4,
 * which decodes it. None of that is here yet.
 *
 * What is here is the part that has to exist before any of it: the link, and
 * the ability to take a new firmware over that link. The order is not
 * arbitrary. The P4 cannot put this chip into download mode -- only EN and
 * WakeUp reach it, and neither is the GPIO9 boot strap -- so after the single
 * manual flash, an over-the-link update is the only way this firmware ever
 * changes. Building the radio first and the update path afterwards would mean
 * every iteration of the radio costs an adapter and two buttons.
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_app_desc.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "scan.h"
#include "wifi.h"
#include "nvs_flash.h"
#include "link.h"
#include "ota.h"

static const char *TAG = "coproc";

/* An RSP is the opcode it answers, then a status byte, then whatever that
 * opcode returns. Packed by hand: both chips are little-endian today and that
 * is exactly the assumption that rots quietly. */
static void reply(uint8_t op, uint8_t status, const void *extra, size_t n)
{
    uint8_t body[RID_LINK_PAYLOAD_MAX];
    body[0] = op;
    body[1] = status;
    if (n > sizeof body - 2) n = sizeof body - 2;
    if (n) memcpy(body + 2, extra, n);
    link_send(RID_LINK_MSG_RSP, body, n + 2);
}

/* THE MODE IS NOT REMEMBERED HERE.
 *
 * PHASE5-ANALYSIS §1.1 weighed a strapping pin (there is none), the C6's own
 * NVS (which vanishes under it when it is reflashed independently) and a boot
 * negotiation, and chose the negotiation. So this chip boots with no radio
 * running at all and waits to be told -- the P4 stays the one place a setting
 * lives, as it already is for every other setting.
 *
 * It also means no reboot to change mode, which is only possible because this
 * is one firmware rather than two slots selected by a flag. */
static uint8_t s_mode = RID_LINK_MODE_RID_SCAN;
static bool    s_mode_set;

static void set_mode(uint8_t mode)
{
    if (s_mode_set && mode == s_mode) return;
    link_mark(LINK_REG_STAGE, LINK_STAGE_MODE_SET);

    switch (mode) {
    case RID_LINK_MODE_RID_SCAN:
        /* BOTH RADIOS, ONE MODE. PHASE5-ANALYSIS §8.1: Remote ID, the BLE
         * scanner and the Wi-Fi survey are views on one stream, not modes
         * competing for the chip -- so this mode runs both and the P4 decides
         * what to keep. A Wi-Fi failure does not cancel BLE: half an ear is
         * better than none, and the status counters say which half. */
        if (!sniff_start()) { ESP_LOGE(TAG, "the BLE radio would not start"); return; }
        if (!wifi_sniff_start()) ESP_LOGE(TAG, "the Wi-Fi radio would not start");
        break;
    case RID_LINK_MODE_WIFI_STA:
    case RID_LINK_MODE_154:
        /* Neither exists yet. Stopping the radio and saying so is the honest
         * answer: silently staying in the mode it was already in would have
         * the P4 believe a switch it asked for had happened. */
        sniff_stop();
        ESP_LOGW(TAG, "mode %u is not built yet; the radio is off", mode);
        break;
    default:
        ESP_LOGW(TAG, "mode %u is not a mode", mode);
        return;
    }
    s_mode = mode;
    s_mode_set = true;
}

static void send_status(void)
{
    rid_link_status_t st = {
        .chip     = RID_LINK_CHIP_C6,
        .mode     = s_mode_set ? s_mode : (uint8_t)RID_LINK_MODE_RID_SCAN,
        .bands    = RID_LINK_BAND_2G4,
        .uptime_s = (uint32_t)(esp_timer_get_time() / 1000000),
    };
    sniff_counters(&st.heard, &st.dropped);

    uint8_t out[RID_LINK_STATUS_LEN];
    const size_t n = rid_link_status_encode(&st, out, sizeof out);
    if (n) link_send_queued(RID_LINK_MSG_STATUS, out, n);
}

static void handle_request(const uint8_t *body, size_t len)
{
    if (len < 1) return;
    const uint8_t op = body[0];
    const uint8_t *arg = body + 1;
    const size_t arglen = len - 1;

    switch (op) {
    case RID_LINK_REQ_VERSION: {
        /* The slot matters as much as the version. Two builds of the same
         * commit report the same string, so the partition is what tells you
         * whether an update actually took -- and, after one, whether the
         * co-processor kept the new image or its bootloader rolled back. */
        const esp_app_desc_t *me = esp_app_get_description();
        const esp_partition_t *run = esp_ota_get_running_partition();
        char out[48];
        const int n = snprintf(out, sizeof out, "%s@%s", me->version,
                               run ? run->label : "?");
        reply(op, RID_LINK_ST_OK, out, (size_t)(n > 0 ? n : 0));
        break;
    }
    case RID_LINK_REQ_LOG_TAIL: {
        char tail[RID_LINK_BODY_MAX - 2];
        const size_t n = link_log_tail(tail, sizeof tail);
        reply(op, RID_LINK_ST_OK, tail, n);
        break;
    }
    case RID_LINK_REQ_OTA_BEGIN: {
        if (arglen != 4) { reply(op, RID_LINK_ST_BAD_STATE, NULL, 0); break; }
        /* THE RADIOS STOP FOR AN UPDATE. A sniffer at work fills the send queue
         * with observations and log lines, and the replies this transfer needs
         * then cannot get out -- an update that fails because the thing being
         * updated was busy being useful. Listening resumes when the P4 sets the
         * mode again, which it does after every update. */
        sniff_stop();
        wifi_sniff_stop();
        const uint32_t total = (uint32_t)arg[0] | ((uint32_t)arg[1] << 8) |
                               ((uint32_t)arg[2] << 16) | ((uint32_t)arg[3] << 24);
        reply(op, ota_begin(total), NULL, 0);
        break;
    }
    case RID_LINK_REQ_OTA_DATA: {
        const ota_status_t st = ota_write(arg, arglen);
        /* Only failures are answered. Acknowledging every chunk would halve
         * the throughput of an update that already crawls, and the hash at
         * the end catches anything lost in silence. */
        if (st != RID_LINK_ST_OK) reply(op, st, NULL, 0);
        break;
    }
    case RID_LINK_REQ_OTA_END:
        if (arglen != 32) { reply(op, RID_LINK_ST_BAD_STATE, NULL, 0); break; }
        reply(op, ota_end(arg), NULL, 0);
        /* On success the next boot runs the new image, and it has to confirm
         * itself or the bootloader puts this one back. */
        break;

    default:
        ESP_LOGW(TAG, "unknown request 0x%02x", op);
        break;
    }
}

void app_main(void)
{
    esp_err_t rc = nvs_flash_init();
    if (rc == ESP_ERR_NVS_NO_FREE_PAGES || rc == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }

    const esp_app_desc_t *me = esp_app_get_description();
    ESP_LOGI(TAG, "Aether co-processor %s (%s)", me->version, me->date);

    if (!link_init()) {
        /* No link means no way in and no way out. Say so and stop, rather
         * than run a radio nobody can talk to or update. */
        ESP_LOGE(TAG, "the link would not start");
        return;
    }

    /* Say what is running the moment the wire is up, so the P4 never has to
     * ask to find out whether an update took.
     *
     * QUEUED, NOT TRANSMITTED. sdio_slave_transmit() blocks until the host
     * takes the packet, and a greeting is exactly the frame the host may not
     * be waiting for -- which held this loop before it reached its first
     * request, and made a working link look like a co-processor that never
     * answers. If nobody ever collects it, the queue drops it and nothing
     * else is affected. */
    link_mark(LINK_REG_STAGE, LINK_STAGE_GREETED);
    link_send_queued(RID_LINK_MSG_STATUS, me->version, strnlen(me->version, 31));

    /* THE LINK WORKING IS THE PROOF. Only now is the running image confirmed:
     * it booted, it reached its main loop, and it can be spoken to -- which is
     * the whole of what a rollback protects against. Confirming at the top of
     * app_main would cancel the rollback for an image that had done nothing.  */
    ota_confirm_running_image();

    /* Only now: before the link is up there is nowhere to send a line, and a
     * log hook that drops everything is worse than the console it replaced. */
    link_log_to_host(true);
    ESP_LOGW(TAG, "log now goes to the host");
    link_mark(LINK_REG_STAGE, LINK_STAGE_LOOPING);

    uint8_t body[RID_LINK_PAYLOAD_MAX];
    uint32_t last_status = 0;
    for (;;) {
        uint8_t type;
        const int n = link_recv(&type, body, sizeof body, 1000);

        /* The timeout is the heartbeat. STATUS carries the mode, the counters
         * and -- the reason it is not optional -- how much the dedupe threw
         * away, which is the only thing that tells a quiet street from a
         * filter that has swallowed everything. */
        const uint32_t t = (uint32_t)(esp_timer_get_time() / 1000);
        if ((uint32_t)(t - last_status) >= 1000) {
            last_status = t;
            send_status();
        }

        if (n < 0) continue;
        link_mark(LINK_REG_STAGE, LINK_STAGE_GOT_FRAME);

        switch (type) {
        case RID_LINK_MSG_PING:
            link_send(RID_LINK_MSG_PING, NULL, 0);
            break;
        case RID_LINK_MSG_MODE_GET:
            send_status();
            break;
        case RID_LINK_MSG_MODE_SET:
            if (n >= 1) set_mode(body[0]);
            send_status();
            break;
        case RID_LINK_MSG_REQ:
            handle_request(body, (size_t)n);
            link_mark(LINK_REG_STAGE, LINK_STAGE_REPLIED);
            break;
        default:
            ESP_LOGW(TAG, "unhandled message 0x%02x", type);
            break;
        }
    }
}
