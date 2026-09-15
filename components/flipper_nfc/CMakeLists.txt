# Flipper Zero's NFC stack, ported to ESP-IDF. See docs/FLIPPER-NFC-PORT.md.
#
# The vendored tree in libraries/flipper-nfc/ is UNTOUCHED (sync = re-run
# tools/vendor-flipper-nfc.sh). This component is the seam: the shim in shim/ and
# the ESP-IDF bridges here. Built up layer by layer -- Layer 1 is just the
# st25r3916 register driver over the SPI bridge.
set(FLIPPER_NFC "${CMAKE_CURRENT_LIST_DIR}/../../libraries/flipper-nfc/lib")

idf_component_register(
    SRCS "flipper_hal_spi.cpp"
         "flipper_furi.c"
         "${FLIPPER_NFC}/drivers/st25r3916.c"
         "${FLIPPER_NFC}/drivers/st25r3916_reg.c"
    INCLUDE_DIRS "shim" "${FLIPPER_NFC}/drivers"
    REQUIRES lilygo_device_driver cpp_bus_driver esp_driver_gpio
             esp_hw_support esp_rom
)

# The vendored C is verbatim upstream; do not fail our stricter warnings on it.
set_source_files_properties(
    "${FLIPPER_NFC}/drivers/st25r3916.c"
    "${FLIPPER_NFC}/drivers/st25r3916_reg.c"
    PROPERTIES COMPILE_OPTIONS "-w"
    DIRECTORY "${CMAKE_CURRENT_LIST_DIR}")
