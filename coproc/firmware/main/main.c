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
#include "nvs_flash.h"
#include "link.h"
#include "ota.h"

static const char *TAG = "coproc";

/* Body layouts. Little-endian, packed, and shared with the P4 -- when this
 * moves into a header both sides include, it moves whole. */
typedef struct __attribute__((packed)) { uint32_t total_len; } ota_begin_body_t;
typedef struct __attribute__((packed)) { uint8_t  sha256[32]; } ota_end_body_t;
typedef struct __attribute__((packed)) { uint8_t  status; }     ota_status_body_t;

static void say(ota_status_t st)
{
    const ota_status_body_t b = { .status = (uint8_t)st };
    link_send(LINK_MSG_OTA_STATUS, &b, sizeof b);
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

    link_send(LINK_MSG_HELLO, me->version, strnlen(me->version, 31));

    /* THE LINK WORKING IS THE PROOF. Only now is the running image confirmed:
     * it booted, it reached its main loop, and it can be spoken to -- which is
     * the whole of what a rollback protects against. Confirming at the top of
     * app_main would cancel the rollback for an image that had done nothing.  */
    ota_confirm_running_image();

    uint8_t body[1200];
    for (;;) {
        link_msg_t type;
        const int n = link_recv(&type, body, sizeof body, 1000);
        if (n < 0) continue;

        switch (type) {
        case LINK_MSG_PING:
            link_send(LINK_MSG_PONG, NULL, 0);
            break;

        case LINK_MSG_OTA_BEGIN:
            if (n != sizeof(ota_begin_body_t)) { say(OTA_ERR_STATE); break; }
            say(ota_begin(((const ota_begin_body_t *)body)->total_len));
            break;

        case LINK_MSG_OTA_DATA: {
            const ota_status_t st = ota_write(body, (size_t)n);
            /* Only failures are answered. Acknowledging every chunk would
             * halve the throughput of an update that already crawls, and the
             * end-of-transfer hash catches anything lost in silence. */
            if (st != OTA_OK) say(st);
            break;
        }

        case LINK_MSG_OTA_END:
            if (n != sizeof(ota_end_body_t)) { say(OTA_ERR_STATE); break; }
            say(ota_end(((const ota_end_body_t *)body)->sha256));
            /* If that succeeded the next boot runs the new image, and it has
             * to confirm itself or the bootloader puts this one back. */
            break;

        default:
            ESP_LOGW(TAG, "unknown message 0x%02x", (unsigned)type);
            break;
        }
    }
}
