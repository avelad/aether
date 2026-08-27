/* Hand the co-processor to the flashing buttons.
 *
 * THIS IS LILYGO'S coprocessor_download_mode, and deliberately not a version
 * of it. An earlier attempt wrote the XL9535's registers directly over I2C to
 * avoid pulling the driver into a helper -- and worked, until the C6 had
 * firmware of its own, at which point the co-processor stopped answering
 * altogether and several hours went into guessing why.
 *
 * The difference was never the register writes. It is InitMinimal(): their
 * helper brings the board up first, and this one did not. What that leaves
 * unconfigured is not obvious from the outside, which is the whole argument
 * for running their sequence rather than an equivalent one.
 *
 * Their sequence, for the base board, is exactly:
 *
 *     driver.InitMinimal();
 *     io_expander->GpioWrite(kEsp32c6En, 1);
 *     vTaskDelay(20 ms);
 *     io_expander->SetGpioMode(kEsp32c6En, kInput);
 *
 * -- release the reset, then let go of the line so the board's own BOOT and
 * RESET buttons own it.
 */
#include <cstdio>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lilygo_device_driver_library.h"

extern "C" void app_main(void)
{
    printf("Aether co-processor download-mode helper\n");

    auto &driver = lilygo_device_driver::TDisplayP4Driver::GetInstance();
    if (!driver.InitMinimal()) {
        printf("Board initialization failed\n");
        return;
    }

    /* A REAL POWER CYCLE FIRST, through the driver's own API.
     *
     * LILYGO's sequence releases the reset -- high, then high impedance -- and
     * that is exactly right for a co-processor being held in reset, which is
     * how it always was for them and how it was here until the C6 had firmware
     * that boots and stays up. Against a running chip it gives no edge at all:
     * no reboot, no BOOT sampled, and an adapter that sees nothing while
     * everyone blames the buttons.
     *
     * So the rail goes off and on first. It is the only reset the P4 has, and
     * SetEsp32c6PowerEnabled is the driver's name for it. */
    if (!driver.SetEsp32c6PowerEnabled(false)) {
        printf("Failed to power the ESP32-C6 down\n");
        return;
    }
    vTaskDelay(pdMS_TO_TICKS(100));

    auto *io_expander = driver.chip().xl9535.get();
    if (io_expander == nullptr ||
        !io_expander->GpioWrite(
            lilygo_device_driver::t_display_p4::gpio::xl9535::kEsp32c6En, 1)) {
        printf("Failed to release ESP32-C6 reset control\n");
        return;
    }
    vTaskDelay(pdMS_TO_TICKS(20));
    if (!io_expander->SetGpioMode(
            lilygo_device_driver::t_display_p4::gpio::xl9535::kEsp32c6En,
            cpp_bus_driver::Xl95x5::Mode::kInput)) {
        printf("Failed to set ESP32-C6 reset control to high impedance\n");
        return;
    }

    printf("Coprocessor preparation completed\n");
    printf("ESP32-C6 reset is released and powered normally\n");
    printf("ESP32-C6 BOOT and reset are controlled by the external buttons\n");

    while (true) vTaskDelay(portMAX_DELAY);
}
