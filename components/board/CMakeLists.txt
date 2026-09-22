# THE NFC STACK IS NOT ON EVERY BOARD, so it cannot be an unconditional
# REQUIRES. lilygo_device_driver's own idf_component.yml pulls
# stsw-st25rfal002_cpp_bus_driver in only for T-Display-P4 V1 and the AIR; on a
# V2 build the dependency solver prints "Skipping optional dependency:
# stsw-st25rfal002_cpp_bus_driver" and the component never exists. Naming it
# here regardless makes the V2 build fail at CMake time on a component that was
# correctly left out.
#
# board_nfc.cpp compiles to an empty stub wherever this is absent, so nothing
# else has to change.
# The MIFARE Classic path moved from our software Crypto1 (components/crypto1)
# to Flipper's transport + cipher (flipper_nfc), so crypto1 is no longer a board
# dependency. The component and its host test stay in the tree.
set(BOARD_REQUIRES
    lvgl__lvgl esp_lcd lilygo_device_driver espressif__esp_video
    esp_driver_jpeg esp_driver_ppa esp_mm fatfs codes flipper_nfc flipper_subghz
    rfscan_acc)

if(NOT CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2)
    list(APPEND BOARD_REQUIRES stsw-st25rfal002_cpp_bus_driver)
endif()

idf_component_register(
    SRCS "board.cpp" "board_nfc.cpp" "board_subghz.cpp" "board_nrf_scan.cpp"
    INCLUDE_DIRS "include"
    REQUIRES ${BOARD_REQUIRES}
)
