idf_component_register(
    SRCS "board.cpp"
    INCLUDE_DIRS "include"
    REQUIRES esp_lcd lilygo_device_driver espressif__esp_video esp_driver_jpeg fatfs
)
