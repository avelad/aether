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

/* The status codes live in rid_link.h: they go on the wire, and a protocol
 * value defined on one side only is a protocol value that drifts. */
#include "rid_link.h"
typedef rid_link_status_code_t ota_status_t;
#define OTA_OK         RID_LINK_ST_OK
#define OTA_ERR_STATE  RID_LINK_ST_BAD_STATE
#define OTA_ERR_SIZE   RID_LINK_ST_TOO_BIG
#define OTA_ERR_WRITE  RID_LINK_ST_WRITE_FAIL
#define OTA_ERR_VERIFY RID_LINK_ST_VERIFY_FAIL

/* Called once at boot: confirms the running image so the bootloader stops
 * counting it as on trial. Nothing else may do this -- an image that marks
 * itself valid before it has proved anything defeats the rollback. */
void ota_confirm_running_image(void);

ota_status_t ota_begin(uint32_t total_len);
ota_status_t ota_write(const uint8_t *data, size_t len);
ota_status_t ota_end(const uint8_t sha256[32]);
