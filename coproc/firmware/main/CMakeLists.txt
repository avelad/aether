idf_component_register(
    SRCS "main.c" "link.c" "ota.c" "scan.c" "wifi.c" "gatt.c" "sta.c" "periph.c"
    INCLUDE_DIRS "."
    REQUIRES esp_wifi wpa_supplicant esp_event bt app_update esp_partition esp_driver_sdio esp_timer nvs_flash mbedtls rid_link odid)
