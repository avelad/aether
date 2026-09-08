idf_component_register(
    SRCS "coproc.c"
    INCLUDE_DIRS "include"
    REQUIRES rid_link board esp_app_format esp_driver_sdmmc sdmmc espressif__esp_serial_slave_link mbedtls)
