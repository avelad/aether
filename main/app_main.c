/*
 * Aether — application entry point.
 *
 * Phase 0 (board bring-up): initialize NVS and the board, log what the hardware
 * reports, and prove the display end-to-end by drawing a colour-band test pattern
 * straight to the esp_lcd panel. LVGL, touch input and the OS shell land in Phase 1
 * (os_ui / os_core); this file will shrink to "init board, hand off to the OS".
 */
#include <stdlib.h>

#include "esp_log.h"
#include "esp_heap_caps.h"
#include "nvs_flash.h"
#include "esp_lcd_panel_ops.h"

#include "board.h"

static const char *TAG = "aether";

/* Draw horizontal colour bands to the panel to confirm the display works. */
static void display_test_pattern(void)
{
    esp_lcd_panel_handle_t panel = board_display_panel();
    if (panel == NULL) {
        ESP_LOGW(TAG, "no panel handle; skipping display test");
        return;
    }

    const board_info_t *bi = board_info();
    const int w = bi->screen_w;
    const int h = bi->screen_h;
    const int band_h = 40;

    uint16_t *buf = heap_caps_malloc((size_t)w * band_h * sizeof(uint16_t),
                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA);
    if (buf == NULL) {
        ESP_LOGE(TAG, "band buffer alloc failed (%d x %d)", w, band_h);
        return;
    }

    /* RGB565: red, green, blue, yellow, cyan, magenta, white, black. */
    static const uint16_t colors[] = {
        0xF800, 0x07E0, 0x001F, 0xFFE0, 0x07FF, 0xF81F, 0xFFFF, 0x0000,
    };
    const int ncolors = sizeof(colors) / sizeof(colors[0]);

    int band = 0;
    for (int y = 0; y < h; y += band_h, band++) {
        int bh = (y + band_h > h) ? (h - y) : band_h;
        uint16_t c = colors[band % ncolors];
        for (int i = 0; i < w * bh; i++) {
            buf[i] = c;
        }
        esp_lcd_panel_draw_bitmap(panel, 0, y, w, y + bh, buf);
    }

    free(buf);
    ESP_LOGI(TAG, "display test pattern drawn (%dx%d)", w, h);
}

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    if (board_init() != ESP_OK) {
        ESP_LOGE(TAG, "board_init failed; halting");
        return;
    }

    const board_info_t *bi = board_info();
    ESP_LOGI(TAG, "Aether on %s (%s) — %dx%d",
             bi->model,
             bi->target == BOARD_TARGET_T_DISPLAY_P4 ? "base" : "AIR",
             bi->screen_w, bi->screen_h);
    ESP_LOGI(TAG, "panel=%d keyboard=%s mic=%s sd=%s battery=%d%%",
             bi->panel,
             bi->has_keyboard ? "yes" : "no",
             bi->has_mic ? "yes" : "no",
             bi->sd_mounted ? "mounted" : "no",
             board_battery_percent());

    display_test_pattern();
}
