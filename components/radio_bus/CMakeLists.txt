# One lock for the shared radio SPI bus (SPI2 on the T-Display-P4): the SX1262,
# and on the keyboard accessory the CC1101, nRF24L01 and ST25R3916.
idf_component_register(SRCS "radio_bus.c" INCLUDE_DIRS "include")
