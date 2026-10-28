# Flipper Zero's sub-GHz stack, ported to ESP-IDF. See docs/apps/SUBGHZ.md.
#
# The vendored tree in libraries/flipper-subghz/ is UNTOUCHED (sync = re-run
# tools/vendor-flipper-subghz.sh). This component is the seam:
#   flipper_subghz_spi.cpp          the CC1101 on the accessory's SPI bus
#   hal/flipper_subghz_chip.c       what upstream's furi_hal_subghz.c does to
#                                   the chip, minus its STM32 timer/DMA
#   hal/flipper_subghz_rmt.c        that timer/DMA, rewritten as RMT
#   flipper_subghz_rx.c             the worker: drain, decode, report
#   flipper_subghz_protocol_defs.c  the trimmed protocol registry
set(FLIPPER_SUBGHZ "${CMAKE_CURRENT_LIST_DIR}/../../libraries/flipper-subghz/lib")

# Vendored upstream sources compiled as-is (see the -w block below). The
# protocol list mirrors flipper_subghz_protocol_defs.c -- add a protocol there
# and here, and nowhere else.
include("${CMAKE_CURRENT_LIST_DIR}/protocol_sources.cmake")
set(FLIPPER_SUBGHZ_VENDORED_SRCS ${FLIPPER_SUBGHZ_PROTOCOL_SRCS})
set(FLIPPER_SUBGHZ_RADIO_SRCS "flipper_subghz_no_cc1101.c")
set(FLIPPER_SUBGHZ_HAS_CC1101 0)
if(NOT SDKCONFIG MATCHES "sdkconfig.t_display_p4_air$")
    set(FLIPPER_SUBGHZ_HAS_CC1101 1)
    set(FLIPPER_SUBGHZ_RADIO_SRCS "flipper_subghz.c" "flipper_subghz_spi.cpp"
        "hal/flipper_subghz_chip.c" "hal/flipper_subghz_rmt.c")
    list(APPEND FLIPPER_SUBGHZ_VENDORED_SRCS
        "${FLIPPER_SUBGHZ}/drivers/cc1101.c"
        "${FLIPPER_SUBGHZ}/subghz/devices/cc1101_configs.c")
endif()

idf_component_register(
    SRCS ${FLIPPER_SUBGHZ_RADIO_SRCS}
         "flipper_subghz_rx.c"
         "flipper_subghz_file.c"
         "flipper_subghz_decode.c"
         "flipper_subghz_stubs.c"
         "flipper_subghz_protocol_defs.c"
         ${FLIPPER_SUBGHZ_VENDORED_SRCS}
    # Only "include" (flipper_subghz.h, the board-facing API) is public.
    #   "shim"                : <furi_hal.h>, <furi_hal_cortex.h> and the
    #                           link-only <lib/flipper_format/*> + stream stubs.
    #                           The Furi CORE (furi.h, FuriString, GPIO/SPI) is
    #                           flipper_core's, shared with the NFC port.
    #   "."                   : "hal/..." from our own sources
    #   "${FLIPPER_SUBGHZ}/.." : <lib/subghz/..>, <lib/toolbox/..> as upstream
    #                           spells them
    #   "${FLIPPER_SUBGHZ}/drivers" : <cc1101.h>, <cc1101_regs.h>
    #   "${FLIPPER_SUBGHZ}/mlib"    : <m-array.h>, reached through the keystore
    #                                 declaration every protocol includes
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "shim" "." "${FLIPPER_SUBGHZ}/.." "${FLIPPER_SUBGHZ}/subghz" "${FLIPPER_SUBGHZ}/drivers"
                      "${FLIPPER_SUBGHZ}/mlib"
    REQUIRES flipper_core lilygo_device_driver cpp_bus_driver radio_bus
             esp_driver_rmt esp_driver_gpio esp_timer esp_rom
)

target_compile_definitions(${COMPONENT_LIB} PRIVATE
    FLIPPER_SUBGHZ_HAS_CC1101=${FLIPPER_SUBGHZ_HAS_CC1101})

# Upstream's C is not ours to hold to our warnings; our own files stay under
# the project's normal ones so real bugs surface.
#
# -Dmalloc: ON THE FLIPPER, malloc RETURNS ZEROED MEMORY. Their memmgr says so
# and their code relies on it -- subghz_protocol_decoder_power_smart_alloc(),
# for one, mallocs its instance and sets two fields, leaving the Manchester
# state uninitialised. Fed from our worker it indexed a four-entry transition
# table with whatever the heap held and took the firmware down with it. The
# replacement lives in flipper_core, because the NFC tree needs the same promise
# and the format library between them is built there.
set_source_files_properties(
    ${FLIPPER_SUBGHZ_VENDORED_SRCS}
    PROPERTIES COMPILE_OPTIONS "-w;-Dmalloc=flipper_core_alloc"
    DIRECTORY "${CMAKE_CURRENT_LIST_DIR}")
