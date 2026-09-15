# Flipper Zero's NFC stack, ported to ESP-IDF. See docs/FLIPPER-NFC-PORT.md.
#
# The vendored tree in libraries/flipper-nfc/ is UNTOUCHED (sync = re-run
# tools/vendor-flipper-nfc.sh). This component is the seam: the shim in shim/,
# the ESP-IDF-specific HAL rewrites in hal/, and the SPI/Furi bridges here.
# Built up layer by layer -- Layer 1 is the st25r3916 register driver, Layer 2
# the furi_hal_nfc transceive engine (this file's hal/*.c) over the SPI bridge.
set(FLIPPER_NFC "${CMAKE_CURRENT_LIST_DIR}/../../libraries/flipper-nfc/lib")

idf_component_register(
    SRCS "flipper_hal_spi.cpp"
         "flipper_furi.c"
         "hal/flipper_hal_nfc.c"
         "hal/flipper_hal_nfc_event.c"
         "hal/flipper_hal_nfc_iso14443a.c"
         "hal/flipper_hal_nfc_irq.c"
         "hal/flipper_hal_nfc_timer.c"
         "${FLIPPER_NFC}/drivers/st25r3916.c"
         "${FLIPPER_NFC}/drivers/st25r3916_reg.c"
    # "shim"          : furi.h, furi_hal_*.h shims
    # "hal"           : furi_hal_nfc_i.h / _tech_i.h (private HAL headers)
    # "${FLIPPER_NFC}/drivers" : <st25r3916_reg.h> from the driver's own sources
    # "${FLIPPER_NFC}"         : <drivers/st25r3916.h>  (private HAL headers)
    # "${FLIPPER_NFC}/.."      : <lib/drivers/st25r3916.h>  (furi_hal_nfc.c)
    INCLUDE_DIRS "shim" "hal" "${FLIPPER_NFC}/drivers" "${FLIPPER_NFC}" "${FLIPPER_NFC}/.."
    REQUIRES lilygo_device_driver cpp_bus_driver esp_driver_gpio
             esp_hw_support esp_rom esp_timer
)

# The st25r3916 register driver is verbatim upstream, and the hal/*.c engine
# files are Flipper's furi_hal_nfc lightly trimmed for the port (STM32 listener
# signal / digital_signal removed); do not fail our stricter warnings on them.
# flipper_hal_nfc_irq.c and _timer.c are our own ESP-IDF code -- kept under the
# project's normal warnings so real bugs surface.
set_source_files_properties(
    "${FLIPPER_NFC}/drivers/st25r3916.c"
    "${FLIPPER_NFC}/drivers/st25r3916_reg.c"
    "hal/flipper_hal_nfc.c"
    "hal/flipper_hal_nfc_event.c"
    "hal/flipper_hal_nfc_iso14443a.c"
    PROPERTIES COMPILE_OPTIONS "-w"
    DIRECTORY "${CMAKE_CURRENT_LIST_DIR}")
