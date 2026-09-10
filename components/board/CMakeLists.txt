idf_component_register(
    SRCS "board.cpp" "board_nfc.cpp"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl esp_lcd lilygo_device_driver stsw-st25rfal002_cpp_bus_driver espressif__esp_video esp_driver_jpeg esp_driver_ppa esp_mm fatfs codes crypto1
)
