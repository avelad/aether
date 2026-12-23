# The radios' SPI: one lock for the shared bus (SPI2 on the T-Display-P4: the
# SX1262, and on the keyboard accessory the CC1101, nRF24L01 and ST25R3916),
# and one DMA reserve for every radio's transfers (radio_spi.c).
idf_component_register(SRCS "radio_bus.c" "radio_spi.c" INCLUDE_DIRS "include"
    PRIV_REQUIRES esp_driver_spi heap esp_hw_support)
target_link_options(${COMPONENT_LIB} INTERFACE
    "LINKER:--wrap=spi_device_polling_transmit"
    "LINKER:--wrap=heap_caps_aligned_alloc")
