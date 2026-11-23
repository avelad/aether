#include "ota.h"
#include <string.h>
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_app_format.h"
#include "mbedtls/sha256.h"

static const char *TAG = "ota";

static esp_ota_handle_t s_handle;
static const esp_partition_t *s_target;
static uint32_t s_expected, s_written;
static mbedtls_sha256_context s_sha;

void ota_confirm_running_image(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(running, &state) != ESP_OK) {
        return;
    }
    if (state != ESP_OTA_IMG_PENDING_VERIFY) {
        return;
    }

    /* REACHING HERE IS THE PROOF. The image booted, the link came up and the
     * main loop is running -- which is as much as this firmware can assert
     * about itself. Marking it valid earlier, at the top of app_main, would
     * confirm an image that had done nothing yet and turn the rollback into
     * decoration. */
    if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
        ESP_LOGI(TAG, "running image confirmed; rollback cancelled");
    } else {
        ESP_LOGE(TAG, "could not confirm the running image");
    }
}

ota_status_t ota_begin(uint32_t total_len)
{
    if (s_handle) {
        ESP_LOGW(TAG, "begin while one is open");
        return OTA_ERR_STATE;
    }

    s_target = esp_ota_get_next_update_partition(NULL);
    if (!s_target) {
        return OTA_ERR_STATE;
    }
    if (total_len == 0 || total_len > s_target->size) {
        ESP_LOGE(
            TAG, "%lu bytes into a %lu byte slot", (unsigned long)total_len, (unsigned long)s_target->size);
        return OTA_ERR_SIZE;
    }
    if (esp_ota_begin(s_target, total_len, &s_handle) != ESP_OK) {
        s_handle = 0;
        return OTA_ERR_WRITE;
    }
    s_expected = total_len;
    s_written = 0;
    mbedtls_sha256_init(&s_sha);
    mbedtls_sha256_starts(&s_sha, 0);
    ESP_LOGI(TAG, "taking %lu bytes into %s", (unsigned long)total_len, s_target->label);
    return OTA_OK;
}

ota_status_t ota_write(const uint8_t *data, size_t len)
{
    if (!s_handle) {
        return OTA_ERR_STATE;
    }
    if (s_written + len > s_expected) {
        return OTA_ERR_SIZE;
    }
    if (esp_ota_write(s_handle, data, len) != ESP_OK) {
        esp_ota_abort(s_handle);
        s_handle = 0;
        return OTA_ERR_WRITE;
    }
    mbedtls_sha256_update(&s_sha, data, len);
    s_written += len;
    return OTA_OK;
}

ota_status_t ota_end(const uint8_t sha256[32])
{
    if (!s_handle) {
        return OTA_ERR_STATE;
    }

    uint8_t got[32];
    mbedtls_sha256_finish(&s_sha, got);
    mbedtls_sha256_free(&s_sha);

    /* CHECKED HERE, NOT ONLY BY THE BOOTLOADER. The bootloader's own checksum
     * says the image is not corrupt; it does not say it is the image the P4
     * meant to send. A truncated transfer that happens to end on a valid
     * boundary is exactly the sort of thing that boots and then behaves
     * strangely. */
    if (s_written != s_expected || memcmp(got, sha256, 32) != 0) {
        ESP_LOGE(TAG, "hash or length disagrees: %lu of %lu bytes", (unsigned long)s_written,
            (unsigned long)s_expected);
        esp_ota_abort(s_handle);
        s_handle = 0;
        return OTA_ERR_VERIFY;
    }

    esp_err_t rc = esp_ota_end(s_handle);
    s_handle = 0;
    if (rc != ESP_OK) {
        return OTA_ERR_VERIFY;
    }
    if (esp_ota_set_boot_partition(s_target) != ESP_OK) {
        return OTA_ERR_WRITE;
    }

    ESP_LOGW(TAG, "new image accepted; it boots next and must confirm itself");
    return OTA_OK;
}
