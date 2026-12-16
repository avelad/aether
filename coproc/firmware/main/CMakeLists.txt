idf_component_register(
    SRCS "main.c" "link.c" "ota.c" "scan.c" "wifi.c" "gatt.c" "sta.c" "periph.c" "sdr.c"
    INCLUDE_DIRS "."
    REQUIRES esp_wifi wpa_supplicant esp_event bt app_update esp_partition esp_driver_sdio esp_timer nvs_flash mbedtls rid_link odid)

# The capture holds the receiver at one gain index through the PHY's own
# force_rx_gain(), which lives in librftest (esp_phy's library directory is
# already on the link path). The C5's capture is not written yet (sdr.c).
if(IDF_TARGET STREQUAL "esp32c6")
    target_link_libraries(${COMPONENT_LIB} INTERFACE librftest.a)
endif()
