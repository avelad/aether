# The NFC stack is on every board this component builds for now: the LILYGO
# driver pulls stsw-st25rfal002_cpp_bus_driver in for the AIR and, since
# f13a77d shared the keyboard expansion between the two revisions, for
# T-Display-P4 V1 and V2 alike. (It used to be V1-only, and naming it on a V2
# build failed at CMake time on a component the solver had left out.)
#
# The MIFARE Classic path moved from our software Crypto1 (components/crypto1)
# to Flipper's transport + cipher (flipper_nfc), so crypto1 is no longer a board
# dependency. The component and its host test stay in the tree.
set(BOARD_REQUIRES
    lvgl__lvgl esp_lcd lilygo_device_driver espressif__esp_video
    esp_driver_jpeg esp_driver_ppa esp_mm fatfs codes flipper_nfc flipper_subghz
    rfscan_acc stsw-st25rfal002_cpp_bus_driver)

idf_component_register(
    SRCS "board.cpp" "board_nfc.cpp" "board_subghz.cpp" "board_nrf_scan.cpp"
    INCLUDE_DIRS "include"
    REQUIRES ${BOARD_REQUIRES}
)
