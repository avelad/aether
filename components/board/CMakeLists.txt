set(BOARD_REQUIRES
    lvgl__lvgl esp_lcd lilygo_device_driver espressif__esp_video
    esp_driver_gptimer esp_driver_jpeg esp_driver_ppa esp_mm fatfs codes app_update radio_bus)
set(BOARD_SRCS "board.cpp" "board_nfc.cpp" "board_walkie.cpp" "board_lora_adsb.cpp" "board_lora_air.cpp"
               "board_radio.cpp" "board_radio_calc.c" "card_fs.c")
if(SDKCONFIG MATCHES "sdkconfig.t_display_p4_v2$")
    list(APPEND BOARD_SRCS "board_usb_power.cpp")
endif()
if(SDKCONFIG MATCHES "sdkconfig.t_display_p4_(v2|air)$")
    list(APPEND BOARD_SRCS "board_volume_keys.cpp" "board_battery_axp517.cpp"
                          "board_axp517_power.cpp" "board_front_led.cpp")
endif()
list(APPEND BOARD_REQUIRES flipper_nfc img_j2k)
if(SDKCONFIG MATCHES "sdkconfig.t_display_p4_air$")
    list(APPEND BOARD_SRCS "board_nrf9151_nmea.c" "board_infrared.cpp" "board_rtc_rx8130ce.cpp")
    list(APPEND BOARD_REQUIRES infrared esp_driver_rmt)
endif()
# Every board has an LR2021 path (V1's LR2021 SKU, V2, AIR); the CC1101 and the
# nRF24 inside these files are built only where the keyboard accessory fits.
list(APPEND BOARD_SRCS "board_subghz.cpp" "board_nrf_scan.cpp" "board_lora_iq.cpp" "board_lora_fft.cpp"
                       "board_lora_pram.cpp" "board_lora_subghz.cpp" "board_lora_fm.cpp" "board_lora_fsk.cpp"
                       "fsk_slicer.c" "lora_fsk_iq.c"
                       "../../libraries/lr2021-iq/src/lr2021_iq.c"
                       "../../libraries/lr2021-iq/src/lr2021_iq_dev.c"
                       "../../libraries/lr2021-iq/src/lr2021_iq_tx.c")
list(APPEND BOARD_REQUIRES flipper_subghz rfscan_acc spec_acc)
# ADS-B on V1's SX1262: antirez/sx1262-adsb's radio program and decoder,
# vendored verbatim, with the measured filter responses it fits against
# (board_sx1262_adsb.cpp); its Sub-GHz receiver (board_sx1262_ook.cpp) and the
# walkie's radio (board_sx1262_fm.cpp). Only V1 can carry an SX1262, so only V1 builds it:
# V2 and the AIR compile none of it.
if(NOT SDKCONFIG MATCHES "sdkconfig.t_display_p4_(v2|air)$")
    set(SX_ADSB "${CMAKE_CURRENT_LIST_DIR}/../../libraries/sx1262-adsb")
    include("${SX_ADSB}/models/assets.cmake")
    list(APPEND BOARD_SRCS "board_sx1262_adsb.cpp" "board_sx1262_ook.cpp" "board_sx1262_fm.cpp"
                           "board_sx1262_spi.cpp" "sx1262_fm_dsp.c" "sx1262_paced.c"
                           "sx1262_sign.c" "sx1262_sign_cap.c" "sx1262_band.c" "board_sx1262_iq.cpp"
                           "zoom_fft.c" "${SX_ADSB}/main/radio.c" "${SX_ADSB}/main/sampler.c"
                           "${SX_ADSB}/main/decoder.c" "${assets}")
    set(BOARD_LDFRAGMENTS "sx1262_adsb_extram.lf")
endif()
list(APPEND BOARD_REQUIRES stsw-st25rfal002_cpp_bus_driver)

idf_component_register(
    SRCS ${BOARD_SRCS}
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "../../libraries/lr2021-iq/include"
    REQUIRES ${BOARD_REQUIRES}
    EMBED_FILES "../../libraries/lr2021-iq/pram/pram.bin" "pram/radio.bin"
    LDFRAGMENTS ${BOARD_LDFRAGMENTS}
)

# The card's volume is parked, never unmounted, and one that does not mount is
# looked at for exFAT (board.cpp).
target_link_options(${COMPONENT_LIB} INTERFACE
    "LINKER:--wrap=esp_vfs_fat_sdcard_unmount"
    "LINKER:--wrap=esp_vfs_fat_sdmmc_mount"
    "LINKER:--wrap=f_mount")

if(SDKCONFIG MATCHES "sdkconfig.t_display_p4_(v2|air)$")
    target_link_options(${COMPONENT_LIB} INTERFACE
        "LINKER:--wrap=_ZN14cpp_bus_driver6Xl95x59GpioWriteENS0_3PinEh"
        "LINKER:--wrap=_ZN14cpp_bus_driver6Xl95x511SetGpioModeENS0_3PinENS0_4ModeE")
endif()

# antirez builds the trellis at -O3 on Xtensa and the nRF52 (a pragma in
# demod/sequence.c). On the P4's RISC-V, which has no vector unit for GCC,
# loop unrolling is what -O3 adds to the trellis; -O3 itself also makes GCC
# misread their preamble gate as uninitialized.
if(SX_ADSB)
    set_source_files_properties("${SX_ADSB}/main/decoder.c" PROPERTIES COMPILE_OPTIONS "-funroll-loops"
        # Their workspace asks for internal RAM first; the seam grants it only
        # while enough is left for DMA (board_sx1262_adsb.cpp).
        COMPILE_DEFINITIONS "heap_caps_calloc=sx1262_adsb_heap_caps_calloc")
endif()
