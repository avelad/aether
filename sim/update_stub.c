/*
 * os_update's device half, on a machine with no flash slots.
 *
 * Two pretend slots and a descriptor that says "a V1 carrying a C6 image", so
 * the Updates app draws what it draws on a board: which system is running, in
 * which slot, and which co-processor it carries. Writes are paced -- about four
 * seconds for a system image -- because the install curtain is a screen whose
 * whole content is the states between "start" and "done".
 */
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "esp_ota_ops.h"
#include "fw_image.h"

static const esp_partition_t s_slots[2] = {
    {.label = "ota_0", .address = 0x30000, .size = 0x7C0000, .erase_size = 4096},
    {.label = "ota_1", .address = 0x7F0000, .size = 0x7C0000, .erase_size = 4096},
};
static int s_running = 0;
static int s_boot = 0;

const esp_partition_t *esp_ota_get_running_partition(void)
{
    return &s_slots[s_running];
}

const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *from)
{
    (void)from;
    return &s_slots[s_running ^ 1];
}

esp_err_t esp_ota_begin(const esp_partition_t *p, size_t size, esp_ota_handle_t *h)
{
    (void)p;
    (void)size;
    *h = 1;
    return ESP_OK;
}

esp_err_t esp_partition_erase_range(const esp_partition_t *p, size_t offset, size_t size)
{
    return offset % p->erase_size == 0 && size % p->erase_size == 0 && offset + size <= p->size ? ESP_OK : ESP_FAIL;
}

esp_err_t esp_ota_write(esp_ota_handle_t h, const void *data, size_t size)
{
    (void)h;
    (void)data;
    /* ~1.2 MB/s: a 4.8 MB system takes about four seconds here. */
    usleep((useconds_t)(size * 1000000ull / (1200u * 1024u)));
    return ESP_OK;
}

esp_err_t esp_ota_end(esp_ota_handle_t h)
{
    (void)h;
    return ESP_OK;
}
esp_err_t esp_ota_abort(esp_ota_handle_t h)
{
    (void)h;
    return ESP_OK;
}

esp_err_t esp_ota_set_boot_partition(const esp_partition_t *p)
{
    s_boot = p == &s_slots[1];
    fprintf(stderr, "I sim: next boot from %s\n", s_slots[s_boot].label);
    return ESP_OK;
}

esp_err_t esp_ota_get_state_partition(const esp_partition_t *p, esp_ota_img_states_t *st)
{
    (void)p;
    *st = ESP_OTA_IMG_VALID;
    return ESP_OK;
}

esp_err_t esp_ota_mark_app_valid_cancel_rollback(void)
{
    return ESP_OK;
}

const aether_fw_desc_t *os_update_sim_desc(void)
{
    static const aether_fw_desc_t d = {
        .magic = AETHER_FW_DESC_MAGIC,
        .format = AETHER_FW_DESC_FORMAT,
        .board = FW_BOARD_V1,
        .coproc_chip = FW_CHIP_ESP32C6,
        .coproc_version = "sim-1a2b3c",
        .coproc_size = 984976,
    };
    return &d;
}
