/*
 * board — implementation over the LILYGO device driver (C++ singleton), exposing
 * the plain-C board API. The target driver class is chosen by Kconfig; the two
 * classes share the same core surface (GetInstance/Init/bus()/screen_info/…), so
 * most of this file is target-agnostic with a few guarded differences.
 */
#include "board.h"

#include "sdkconfig.h"
#include "esp_log.h"
#include "lilygo_device_driver_library.h"

static const char *TAG = "board";
static board_info_t s_info;

#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4)
using Driver = lilygo_device_driver::TDisplayP4Driver;
static constexpr board_target_t kTarget = BOARD_TARGET_T_DISPLAY_P4;
#define BOARD_IS_BASE 1
#elif defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
using Driver = lilygo_device_driver::TDisplayP4AirDriver;
static constexpr board_target_t kTarget = BOARD_TARGET_T_DISPLAY_P4_AIR;
#define BOARD_IS_BASE 0
#else
#error "No LILYGO device selected. Set CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4[_AIR] in sdkconfig.defaults.<target>."
#endif

extern "C" esp_err_t board_init(void)
{
    auto &d = Driver::GetInstance();
    if (!d.Init(Driver::InitMode::kSync)) {
        ESP_LOGE(TAG, "device driver Init() failed");
        return ESP_FAIL;
    }

    s_info.target = kTarget;
    s_info.model  = d.device_model_info().name;
    const auto &si = d.screen_info();
    s_info.screen_w = si.width;
    s_info.screen_h = si.height;
    s_info.sd_mounted = d.InitSdmmc("/sdcard");
    if (!s_info.sd_mounted) {
        ESP_LOGW(TAG, "microSD not mounted (card absent or InitSdmmc failed)");
    }

#if BOARD_IS_BASE
    /* Base board: TFT carries a GT9895 touch, AMOLED does not. */
    s_info.panel = d.IsGt9895Ready() ? BOARD_PANEL_TFT : BOARD_PANEL_AMOLED;
    s_info.has_keyboard = d.keyboard_connected();
    s_info.has_mic = d.IsEs8311Ready();  /* TODO(phase1): true mic-presence probe */
#else
    s_info.panel = BOARD_PANEL_AMOLED;   /* AIR: HI8561 */
    s_info.has_keyboard = false;          /* no keyboard accessory on AIR */
    s_info.has_mic = false;               /* TODO(phase6): ES8389 mic probe */
#endif

    ESP_LOGI(TAG, "%s ready — %dx%d panel=%d kbd=%d mic=%d sd=%d",
             s_info.model, s_info.screen_w, s_info.screen_h, s_info.panel,
             s_info.has_keyboard, s_info.has_mic, s_info.sd_mounted);
    return ESP_OK;
}

extern "C" const board_info_t *board_info(void)
{
    return &s_info;
}

extern "C" esp_lcd_panel_handle_t board_display_panel(void)
{
    auto &d = Driver::GetInstance();
    auto mipi = d.bus().screen_mipi_bus;
    return mipi ? mipi->device_handle() : nullptr;
}

extern "C" esp_err_t board_set_brightness(uint8_t percent)
{
    (void)percent;
    /* TODO(phase1): drive the PWM backlight (TFT) via chip().hi8561_backlight, or
     * the AMOLED brightness command. Needs the cpp_bus_driver Pwm/Hi8561 API. */
    return ESP_ERR_NOT_SUPPORTED;
}

extern "C" int board_battery_percent(void)
{
    /* TODO(phase1): read state-of-charge from the fuel gauge / PMIC
     * (BQ27220 on base, AXP517 on AIR). */
    return -1;
}
