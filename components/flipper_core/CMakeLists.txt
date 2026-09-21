# The Furi core shim: the half of Flipper's OS layer that has nothing to do with
# which chip is being driven. Both ports stand on it -- flipper_nfc (ST25R3916)
# and flipper_subghz (CC1101) -- which is why it is its own component rather
# than living inside whichever port was written first.
#
# What is here: FreeRTOS-backed threads, per-thread flags, mutexes and delays;
# FuriString; the RNG; the generic GPIO shim with its chip-select sentinels; and
# furi_crash_impl. What is NOT here: anything that knows a register map, a bus
# or a protocol. See docs/FLIPPER-NFC-PORT.md and docs/SUBGHZ-PORT.md.
idf_component_register(
    SRCS "flipper_furi.c"
         "flipper_furi_string.c"
         "flipper_furi_hal.c"
         "flipper_furi_crash.c"
    # Public on purpose: <furi.h>, <furi_string.h>, <furi_hal_gpio.h>,
    # <furi_hal_spi.h>, <core/check.h>, <furi/furi.h> are what the vendored
    # trees in both ports include.
    INCLUDE_DIRS "shim"
    REQUIRES esp_driver_gpio esp_rom
)
