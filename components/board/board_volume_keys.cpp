#include "board_volume_keys.h"
#include "driver/gpio.h"
#include "sdkconfig.h"
#if defined(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
#include "device/t_display_p4_air/config.h"
namespace buttons = lilygo_device_driver::t_display_p4_air::gpio::button;
static_assert(buttons::kKey == 49);
#else
#include "device/t_display_p4/v2/config.h"
namespace buttons = lilygo_device_driver::t_display_p4::gpio::button;
static_assert(buttons::kKey == 26);
#endif
static_assert(buttons::kEsp32p4Boot == 35);
static bool ready;
extern "C" bool board_volume_keys_start(void)
{
    gpio_config_t config = {};
    config.pin_bit_mask = (1ULL << buttons::kEsp32p4Boot) | (1ULL << buttons::kKey);
    config.mode = GPIO_MODE_INPUT;
    config.pull_up_en = GPIO_PULLUP_ENABLE;
    config.pull_down_en = GPIO_PULLDOWN_DISABLE;
    config.intr_type = GPIO_INTR_DISABLE;
    ready = gpio_config(&config) == ESP_OK;
    return ready;
}
extern "C" bool board_volume_keys_read(bool *up, bool *down)
{
    if (!ready || !up || !down) {
        return false;
    }
    *up = gpio_get_level((gpio_num_t)buttons::kEsp32p4Boot) == 0;
    *down = gpio_get_level((gpio_num_t)buttons::kKey) == 0;
    return true;
}
