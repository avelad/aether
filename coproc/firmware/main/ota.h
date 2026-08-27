/* Taking a new firmware over the link.
 *
 * THE ONLY ROUTE IN. The P4 cannot put this chip into download mode -- only EN
 * and WakeUp reach it, and neither is the GPIO9 boot strap -- so once the
 * single manual flash is done, this is how the firmware is ever changed again.
 * It therefore has to run in EVERY mode, including whatever the radio is busy
 * with, and it must never be the thing that breaks.
 *
 * Rollback is enforced by the bootloader (CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE):
 * a new image has to mark itself valid, and one that cannot is undone on the
 * next boot. On the P4 that is prudence; here it is the difference between a
 * bad build and a radio that needs a screwdriver. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Status codes carried in LINK_MSG_OTA_STATUS. Protocol; do not renumber. */
typedef enum {
    OTA_OK          = 0x00,
    OTA_ERR_STATE   = 0x01,  /* begin/data/end out of order */
    OTA_ERR_SIZE    = 0x02,  /* larger than the slot */
    OTA_ERR_WRITE   = 0x03,
    OTA_ERR_VERIFY  = 0x04,  /* the image is not valid, or the hash disagrees */
} ota_status_t;

/* Called once at boot: confirms the running image so the bootloader stops
 * counting it as on trial. Nothing else may do this -- an image that marks
 * itself valid before it has proved anything defeats the rollback. */
void ota_confirm_running_image(void);

ota_status_t ota_begin(uint32_t total_len);
ota_status_t ota_write(const uint8_t *data, size_t len);
ota_status_t ota_end(const uint8_t sha256[32]);
