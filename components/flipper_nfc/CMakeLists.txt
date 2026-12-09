# Flipper Zero's NFC stack, ported to ESP-IDF. See docs/apps/NFC.md.
#
# The vendored tree in libraries/flipper-nfc/ is UNTOUCHED (sync = re-run
# tools/vendor-flipper-nfc.sh). This component is the seam: the shim in shim/,
# the ESP-IDF-specific HAL rewrites in hal/, and the SPI/Furi bridges here.
# Built up layer by layer:
#   Layer 1  st25r3916 register driver over the SPI bridge
#   Layer 2  furi_hal_nfc transceive engine (hal/*.c)
#   Layer 3  lib/nfc pollers   -- ISO14443-3A + MIFARE Classic, read/write path
#   Layer 3  lib/nfc listeners -- ISO14443-3A + MIFARE Ultralight/NTAG, emulate path
set(FLIPPER_NFC "${CMAKE_CURRENT_LIST_DIR}/../../libraries/flipper-nfc/lib")

# Vendored upstream sources compiled as-is (see the -w block below).
include(${CMAKE_CURRENT_LIST_DIR}/file_sources.cmake)
set(FLIPPER_NFC_VENDORED_SRCS
    ${FLIPPER_NFC_MODEL_SRCS}
    # driver
    "${FLIPPER_NFC}/drivers/st25r3916.c"
    "${FLIPPER_NFC}/drivers/st25r3916_reg.c"
    # framework
    "${FLIPPER_NFC}/nfc/nfc.c"
    "${FLIPPER_NFC}/nfc/nfc_poller.c"
    "${FLIPPER_NFC}/nfc/protocols/nfc_protocol.c"
    # protocols: ISO14443-3A + MIFARE Classic
    "${FLIPPER_NFC}/nfc/protocols/iso14443_3a/iso14443_3a_poller.c"
    "${FLIPPER_NFC}/nfc/protocols/iso14443_3a/iso14443_3a_poller_i.c"
    "${FLIPPER_NFC}/nfc/protocols/mf_classic/mf_classic_listener.c"
    "${FLIPPER_NFC}/nfc/protocols/mf_classic/mf_classic_poller.c"
    "${FLIPPER_NFC}/nfc/protocols/mf_classic/mf_classic_poller_i.c"
    "${FLIPPER_NFC}/nfc/protocols/mf_classic/mf_classic_poller_sync.c"
    "${FLIPPER_NFC}/nfc/protocols/mf_ultralight/mf_ultralight_poller.c"
    "${FLIPPER_NFC}/nfc/protocols/mf_ultralight/mf_ultralight_poller_i.c"
    # listeners (emulate): ISO14443-3A + MIFARE Ultralight/NTAG. The generic
    # NfcListener front-end (nfc_listener.c) is bypassed -- it needs nfc_device.c
    # (all-protocols model + flipper_format load/save) which we do not carry;
    # flipper_nfc_emu.c builds the listener chain by hand. See that file.
    "${FLIPPER_NFC}/nfc/protocols/iso14443_3a/iso14443_3a_listener.c"
    "${FLIPPER_NFC}/nfc/protocols/iso14443_3a/iso14443_3a_listener_i.c"
    "${FLIPPER_NFC}/nfc/protocols/mf_ultralight/mf_ultralight_listener.c"
    "${FLIPPER_NFC}/nfc/protocols/mf_ultralight/mf_ultralight_listener_i.c"
    "${FLIPPER_NFC}/nfc/protocols/iso14443_4a/iso14443_4a_poller.c"
    "${FLIPPER_NFC}/nfc/protocols/iso14443_4a/iso14443_4a_poller_i.c"
    "${FLIPPER_NFC}/nfc/helpers/iso14443_4_layer.c"
    "${FLIPPER_NFC}/nfc/protocols/iso15693_3/iso15693_3_listener.c"
    "${FLIPPER_NFC}/nfc/protocols/iso15693_3/iso15693_3_listener_i.c"
    "${FLIPPER_NFC}/nfc/protocols/slix/slix_listener.c"
    "${FLIPPER_NFC}/nfc/protocols/slix/slix_listener_i.c"
    "${FLIPPER_NFC}/nfc/helpers/iso13239_crc.c"
    # helpers + toolbox
    "${FLIPPER_NFC}/nfc/helpers/crypto1.c"
    "${FLIPPER_NFC}/nfc/helpers/iso14443_crc.c"
    "${FLIPPER_NFC}/nfc/helpers/nfc_util.c"
)

idf_component_register(
    SRCS "flipper_nfc_file.c"
         "flipper_nfc_profile_keys.c"
         "flipper_nfc_antenna.c"
         "flipper_nfc_ultralight.c"
         "flipper_nfc_ultralight_i2c.c"
         "flipper_nfc_magic.c"
         "flipper_nfc_magic_data.c"
         "flipper_nfc_magic_gen2.c"
         "flipper_nfc_type4.c"
         "flipper_nfc_type4_data.c"
         "flipper_nfc_bac.c"
         "flipper_nfc_pace.c"
         "flipper_nfc_passport.c"
         "flipper_nfc_passport_auth.c"
         "flipper_nfc_csca_keys.c"
         "flipper_nfc_chip_auth.c"
         "flipper_desfire.c"
         "flipper_nfc_isodep.c"
         "flipper_hal_spi.cpp"
         "flipper_furi_stubs.c"
         "flipper_nfc_poller_defs.c"
         "flipper_nfc_mfc.c"
         "flipper_mfc_restore.c"
         "flipper_mfc_seed.c"
         "flipper_keys_dict.c"
         "flipper_mfc_recovery.c"
         "flipper_mfc_prng.c"
         "flipper_nested_solver.c"
         "flipper_nfc_emu.c"
         "flipper_desfire_target.c"
         "flipper_ndef_target.c"
         "flipper_nfc_felica.c"
         "flipper_nfc_ul_unlock.c"
         "hal/flipper_hal_nfc_felica.c"
         "${FLIPPER_NFC}/nfc/helpers/felica_crc.c"
         "flipper_nfc_v_signal.c"
         "flipper_nfc_v_signal.cpp"
         "hal/flipper_hal_nfc_iso15693.c"
         "flipper_nfc_signal.c"
         "flipper_nfc_signal.cpp"
         "hal/flipper_hal_nfc.c"
         "hal/flipper_hal_nfc_event.c"
         "flipper_nfc_select.c"
         "hal/flipper_hal_nfc_iso14443a.c"
         "hal/flipper_hal_nfc_irq.c"
         "hal/flipper_hal_nfc_timer.c"
         ${FLIPPER_NFC_VENDORED_SRCS}
    # Only "include" (the board-facing API, e.g. flipper_nfc_mfc.h) is public.
    # Everything else -- the Furi shim, the private HAL headers and the vendored
    # tree -- is internal to this component's own sources:
    #   "shim"          : the NFC-specific shim headers -- furi_hal_nfc.h,
    #                     <toolbox/*>, <stream/*>, <storage/*>, flipper_format.h.
    #                     The Furi core (furi.h, furi_string.h, furi_hal_gpio.h,
    #                     furi_hal_spi.h, <core/*>, <furi/*>) is flipper_core's,
    #                     shared with the sub-GHz port.
    #   "hal"           : furi_hal_nfc_i.h / _tech_i.h (private HAL headers)
    #   "${FLIPPER_NFC}/drivers" : <st25r3916_reg.h> from the driver's sources
    #   "${FLIPPER_NFC}"         : <drivers/..>, <nfc/..>, <bit_lib/..>, <toolbox/..>
    #   "${FLIPPER_NFC}/nfc"     : <helpers/..>, <protocols/..> (lib-relative)
    #   "${FLIPPER_NFC}/.."      : <lib/nfc/..>, <lib/bit_lib/..> forms
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "../board/include" "shim" "hal" "${FLIPPER_NFC}/drivers" "${FLIPPER_NFC}"
                      "${FLIPPER_NFC}/nfc" "${FLIPPER_NFC}/toolbox" "${FLIPPER_NFC}/.."
    # Flipper's ~2000-key MIFARE Classic dictionary, embedded in flash and
    # streamed to the poller (flipper_nfc_mfc.c). Vendored by the vendor script.
    EMBED_TXTFILES "../../libraries/flipper-nfc/assets/mf_classic_dict.nfc"
                  "../../libraries/flipper-nfc/assets/mf_ultralight_c_dict.nfc"
    # mbedtls: the MIFARE Ultralight-C AUTHENTICATE path uses 3DES
    # (mbedtls_des3_*), gated by CONFIG_MBEDTLS_DES_C (set in sdkconfig.defaults).
    # shim/mbedtls/include/mbedtls/des.h redirects Flipper's in-tree include.
    REQUIRES flipper_core lilygo_device_driver cpp_bus_driver esp_driver_gpio
             esp_hw_support esp_rom esp_timer mbedtls esp_driver_rmt esp_driver_gptimer radio_bus
)

# The vendored upstream C, and the hal/*.c engine files (Flipper's furi_hal_nfc
# lightly trimmed for the port), are not ours to satisfy our stricter warnings.
# flipper_hal_*.c irq/timer and flipper_nfc_poller_defs.c are our own code --
# kept under the project's normal warnings so real bugs surface.
set_source_files_properties(
    ${FLIPPER_NFC_VENDORED_SRCS}
    "hal/flipper_hal_nfc.c"
    "hal/flipper_hal_nfc_event.c"
    "hal/flipper_hal_nfc_iso14443a.c"
    PROPERTIES COMPILE_OPTIONS "-w"
    DIRECTORY "${CMAKE_CURRENT_LIST_DIR}")

# iso14443_3a_listener_i.c is the one vendored NFC source that never includes
# <furi.h> itself (upstream Flipper force-includes it project-wide). GCC 14 turns
# the resulting implicit furi_assert / FURI_LOG_W declarations into hard errors
# even under -w, so force the shim's furi.h in for this file.
set_source_files_properties(
    "${FLIPPER_NFC}/nfc/protocols/iso14443_3a/iso14443_3a_listener_i.c"
    PROPERTIES COMPILE_OPTIONS "-w;-include;${CMAKE_CURRENT_LIST_DIR}/../flipper_core/shim/furi.h"
    DIRECTORY "${CMAKE_CURRENT_LIST_DIR}")

# The board port adds directed SELECT for a UID already resolved by RFAL.
# Leave the upstream activation available for operations without a target.
set_source_files_properties(
    "${FLIPPER_NFC}/nfc/protocols/iso14443_3a/iso14443_3a_poller_i.c"
    PROPERTIES COMPILE_OPTIONS "-w;-Diso14443_3a_poller_activate=flipper_nfc_unselected_activate"
    DIRECTORY "${CMAKE_CURRENT_LIST_DIR}")

# flipper_hal_spi.cpp is the one TU that meets both st25r3916 worlds: it pulls in
# the cpp_bus_driver (RFAL's <st25r3916_com.h>), while this component's own
# include path carries Flipper's <drivers/st25r3916_reg.h>. Both describe the
# same chip's registers to the same values, but the preprocessor still warns on
# every redefinition -- which -Werror turns fatal. Silence the PREPROCESSOR only
# (-Wp,-w), so real compiler warnings in our bridge still surface.
set_source_files_properties(
    "flipper_hal_spi.cpp"
    PROPERTIES COMPILE_OPTIONS "-Wp,-w"
    DIRECTORY "${CMAKE_CURRENT_LIST_DIR}")

# Flipper allocations are zeroed. Classic's data maps, poller mode/context and
# listener protocol state rely on that contract, including recycled heap memory.
set_source_files_properties(
    ${FLIPPER_NFC_MODEL_SRCS}
    "${FLIPPER_NFC}/nfc/protocols/mf_ultralight/mf_ultralight_poller.c"
    "${FLIPPER_NFC}/nfc/protocols/mf_ultralight/mf_ultralight_poller_i.c"
    "${FLIPPER_NFC}/nfc/protocols/iso14443_4a/iso14443_4a_poller.c"
    "${FLIPPER_NFC}/nfc/protocols/iso14443_4a/iso14443_4a_poller_i.c"
    "${FLIPPER_NFC}/nfc/helpers/iso14443_4_layer.c"
    "${FLIPPER_NFC}/nfc/protocols/mf_classic/mf_classic_poller.c"
    "${FLIPPER_NFC}/nfc/protocols/mf_classic/mf_classic_listener.c"
    PROPERTIES COMPILE_OPTIONS "-w;-Dmalloc=flipper_core_alloc;-include;stdlib.h;-include;${CMAKE_CURRENT_LIST_DIR}/../flipper_core/shim/furi.h;-include;stdio.h"
    DIRECTORY "${CMAKE_CURRENT_LIST_DIR}")

# Calibration scans increasing PRNG distances. Preserve the polynomial with a
# bounded jump-ahead/sequential cache, avoiding quadratic recomputation.
set_source_files_properties("${FLIPPER_NFC}/nfc/protocols/mf_classic/mf_classic_poller.c"
    PROPERTIES COMPILE_OPTIONS "-w;-Dmalloc=flipper_core_alloc;-include;stdlib.h;-Dcrypto1_prng_successor=flipper_mfc_prng_successor"
    DIRECTORY "${CMAKE_CURRENT_LIST_DIR}")
set_source_files_properties("flipper_nested_solver.c" PROPERTIES COMPILE_OPTIONS "-O3")

# Keep I2C reads and listener pages consistent with the canonical .nfc layout.
# Narrow seams leave the vendored source untouched and preserve native auth.
set_source_files_properties("${FLIPPER_NFC}/nfc/protocols/mf_ultralight/mf_ultralight_listener_i.c"
    PROPERTIES COMPILE_DEFINITIONS "mf_ultralight_i2c_provide_page_by_requested=flipper_ultralight_upstream_i2c_page"
    DIRECTORY "${CMAKE_CURRENT_LIST_DIR}")
set_source_files_properties("${FLIPPER_NFC}/nfc/protocols/mf_ultralight/mf_ultralight_listener.c"
    PROPERTIES COMPILE_OPTIONS "-w;-Dmalloc=flipper_core_alloc;-include;stdlib.h;-include;${CMAKE_CURRENT_LIST_DIR}/flipper_nfc_ultralight_listener.h"
    DIRECTORY "${CMAKE_CURRENT_LIST_DIR}")

set_source_files_properties("${FLIPPER_NFC}/nfc/protocols/mf_ultralight/mf_ultralight_poller_i.c"
    PROPERTIES COMPILE_DEFINITIONS "mf_ultralight_poller_read_page_from_sector=flipper_ultralight_upstream_sector_read"
    DIRECTORY "${CMAKE_CURRENT_LIST_DIR}")

# Listener state follows the zero-filled allocation contract of Furi.
set_source_files_properties(
    "${FLIPPER_NFC}/nfc/protocols/iso15693_3/iso15693_3_listener.c"
    "${FLIPPER_NFC}/nfc/protocols/iso15693_3/iso15693_3_listener_i.c"
    "${FLIPPER_NFC}/nfc/protocols/slix/slix_listener.c"
    "${FLIPPER_NFC}/nfc/protocols/slix/slix_listener_i.c"
    PROPERTIES COMPILE_OPTIONS "-w;-Dmalloc=flipper_core_alloc;-include;stdlib.h;-include;${CMAKE_CURRENT_LIST_DIR}/../flipper_core/shim/furi.h"
    DIRECTORY "${CMAKE_CURRENT_LIST_DIR}")
# Our model seam keeps the project's diagnostics enabled.
set_source_files_properties("flipper_nfc_v.c" PROPERTIES COMPILE_OPTIONS "")

set_property(SOURCE "${FLIPPER_NFC}/nfc/protocols/slix/slix_listener_i.c"
    APPEND PROPERTY COMPILE_OPTIONS "-include" "${CMAKE_CURRENT_LIST_DIR}/flipper_nfc_slix_listener.h")
