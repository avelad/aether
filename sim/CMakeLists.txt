# Host build of the Aether UI. See sim/README.md for what this can and
# cannot tell us -- in short: layout and logic yes, performance, memory and
# touch usability no.
cmake_minimum_required(VERSION 3.16)
project(aether_sim C CXX)

set(CMAKE_C_STANDARD 11)
set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED sdl2)

# LVGL reads the device's own CONFIG_LV_* switches, generated from sdkconfig by
# gen_lv_kconfig.py. Nothing is translated, so nothing can drift.
#
# THE V1 IMAGE'S sdkconfig, NOT THE BARE `sdkconfig`. Nothing regenerates the
# bare one -- every real build names its variant's -- so it was a months-old
# copy, and after the LVGL 9.6 bump it lacked the CONFIG_LV_STDLIB_BUILTIN that
# lv_conf_internal.h now keys Kconfig detection on: the simulator would have
# quietly compiled LVGL's defaults instead of the device's switches.
set(LV_SDKCONFIG ${ROOT}/sdkconfig.t_display_p4)
if(NOT EXISTS ${LV_SDKCONFIG})
    message(FATAL_ERROR "${LV_SDKCONFIG} is missing: run `npm run build:v1` once, "
                        "the simulator takes LVGL's configuration from it.")
endif()
add_custom_command(
    OUTPUT ${CMAKE_CURRENT_SOURCE_DIR}/sdkconfig_lv.h
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/gen_lv_kconfig.py
            ${LV_SDKCONFIG} ${CMAKE_CURRENT_SOURCE_DIR}/sdkconfig_lv.h
    DEPENDS ${LV_SDKCONFIG} ${CMAKE_CURRENT_SOURCE_DIR}/gen_lv_kconfig.py
    COMMENT "Copying CONFIG_LV_* from sdkconfig")
add_custom_target(lvconf DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/sdkconfig_lv.h)

# Glob rather than list, so a new component cannot silently drop out of the
# simulator and go unlooked-at.
# Every component's string tables, generated from its i18n/<PREFIX>/*.json.
# Regenerated on every configure AND on every build, so a translation cannot be
# edited and forgotten — a checked-in generated file fails silently, with the
# old string simply still there.
set(I18N_OUT ${CMAKE_BINARY_DIR}/i18n)
file(MAKE_DIRECTORY ${I18N_OUT})
file(GLOB I18N_DIRS LIST_DIRECTORIES true ${ROOT}/components/*/i18n/*)
set(I18N_INC)
foreach(d ${I18N_DIRS})
    if(IS_DIRECTORY ${d})
        get_filename_component(pfx ${d} NAME)
        get_filename_component(cdir ${d} DIRECTORY)
        get_filename_component(cdir ${cdir} DIRECTORY)
        get_filename_component(cname ${cdir} NAME)
        set(out ${I18N_OUT}/${cname}_i18n_${pfx}.inc)
        file(GLOB jsons ${d}/*)
        add_custom_command(OUTPUT ${out}
            COMMAND python3 ${ROOT}/tools/gen-i18n.py ${d} ${pfx} ${out}
            DEPENDS ${jsons} ${ROOT}/tools/gen-i18n.py
            COMMENT "i18n: ${cname} ${pfx}" VERBATIM)
        list(APPEND I18N_INC ${out})
    endif()
endforeach()
add_custom_target(aether_i18n DEPENDS ${I18N_INC})

file(GLOB LVGL_SRC ${ROOT}/managed_components/lvgl__lvgl/src/*.c)
file(GLOB_RECURSE LVGL_SRC_ALL ${ROOT}/managed_components/lvgl__lvgl/src/*.c)
# LVGL's snapshot pointer-returning API uses LV_RESULT_INVALID (zero) in its
# object-check macro. C accepts this null pointer constant; Clang warns about
# its non-literal spelling. Keep this exception on that upstream source only.
if(CMAKE_C_COMPILER_ID MATCHES "Clang")
    set_property(SOURCE ${ROOT}/managed_components/lvgl__lvgl/src/draw/snapshot/lv_snapshot.c
        APPEND PROPERTY COMPILE_OPTIONS -Wno-non-literal-null-conversion)
endif()
file(GLOB_RECURSE IR_PROTOCOLS ${ROOT}/libraries/flipper-infrared/encoder_decoder/*.c)
set(IR_ASSETS_HEADER ${CMAKE_BINARY_DIR}/infrared_assets.inc)
add_custom_command(OUTPUT ${IR_ASSETS_HEADER}
    COMMAND python3 ${ROOT}/tools/gen-infrared-assets.py ${ROOT}/libraries/flipper-infrared/assets ${ROOT}/libraries/flipper-infrared/UPSTREAM.md ${IR_ASSETS_HEADER}
    DEPENDS ${ROOT}/tools/gen-infrared-assets.py ${ROOT}/libraries/flipper-infrared/UPSTREAM.md ${ROOT}/libraries/flipper-infrared/assets/tv.ir ${ROOT}/libraries/flipper-infrared/assets/audio.ir ${ROOT}/libraries/flipper-infrared/assets/projector.ir ${ROOT}/libraries/flipper-infrared/assets/ac.ir)
set_source_files_properties(${IR_PROTOCOLS} PROPERTIES COMPILE_OPTIONS "-w;-Dmalloc=flipper_core_alloc;-include;${ROOT}/components/infrared/upstream_alloc.h")
file(GLOB APP_SRC ${ROOT}/components/app_*/*.c)
file(GLOB OS_SRC  ${ROOT}/components/os_*/*.c)
file(GLOB SVC_SRC ${ROOT}/components/svc_*/*.c)
file(GLOB MISC_SRC ${ROOT}/components/assets/*.c
                   ${ROOT}/components/file_ops/*.c
                   ${ROOT}/components/image_decode/*.c
                   ${ROOT}/components/codes/*.c
                   ${ROOT}/components/cal_dates/*.c
                   ${ROOT}/components/alarm_sched/*.c
                   ${ROOT}/components/calc_engine/*.c
                   ${ROOT}/components/conv_engine/*.c
                   ${ROOT}/components/chrono/*.c
                   ${ROOT}/components/maptile/*.c
                   ${ROOT}/components/rfscan_acc/*.c
                   ${ROOT}/components/spec_acc/*.c
                   ${ROOT}/components/sdr_dsp/*.c
                   ${ROOT}/components/subghz_library/*.c
                   ${ROOT}/components/scan_metrics/*.c
                   ${ROOT}/components/scan_table/*.c
                   ${ROOT}/components/ident_cache/*.c
                   ${ROOT}/components/os_storage/*.c
                   ${ROOT}/components/fw_image/*.c
                   ${ROOT}/components/aeapp/*.c
                   ${ROOT}/components/store_catalog/*.c
                   ${ROOT}/components/os_modal/*.c
                   ${ROOT}/components/os_empty/*.c
                   ${ROOT}/components/svc_net/net_creds.c
                   ${ROOT}/components/svc_net/svc_net_wifi.c
                   ${ROOT}/components/ble_adv/*.c
                   ${ROOT}/components/rid_table/*.c
                   ${ROOT}/components/adsb/*.c
                   ${ROOT}/components/air868/*.c
                   ${ROOT}/components/vendor_db/*.c
                   ${ROOT}/components/vcard/*.c
                   ${ROOT}/components/dirfmt/*.c
                   ${ROOT}/components/ical/*.c
                   ${ROOT}/components/emoji/*.c
                   ${ROOT}/components/meshtastic/*.c
                   ${ROOT}/components/svc_calendar/*.c
                   ${ROOT}/components/odid/*.c
                   ${ROOT}/components/odid/libopendroneid/opendroneid.c)

# os_ui talks to MIPI-DSI; the simulator supplies its own with the same API.
list(FILTER OS_SRC EXCLUDE REGEX "os_ui/os_ui\\.c$")
# The volume adapters preserve V1 firmware sources. Host runs choose the board
# at runtime, so use their V1 fallback rather than linking both implementations.
list(FILTER OS_SRC EXCLUDE REGEX "os_audio/os_audio\\.c$")
list(FILTER OS_SRC EXCLUDE REGEX "os_ctrl/os_ctrl\\.c$")
list(FILTER APP_SRC EXCLUDE REGEX "app_settings/app_settings\\.c$")
# os_store is LittleFS on a flash partition; the host gets a POSIX stand-in.
list(FILTER OS_SRC EXCLUDE REGEX "os_store/os_store\\.c$")
# AIR's keyboard LED implementation replaces the base one on that board;
# the simulator models the base board and must link only its implementation.
list(FILTER OS_SRC EXCLUDE REGEX "os_kbdled/os_kbdled_air\\.c$")
# os_appload's ELF loader and executable-PSRAM alias are the device's; the
# simulator opens each app as a host shared object instead (appload_sim.c).
list(FILTER OS_SRC EXCLUDE REGEX "os_appload/appload_(elf|exec)\\.c$")
# The file service's UART0 port is the device's; the simulator's is a
# pseudo-terminal (filesvc_sim.c).
list(FILTER OS_SRC EXCLUDE REGEX "os_filesvc/filesvc_uart\\.c$")
# The screenshot needs the P4's JPEG encoder, which the host has not got.
# It builds and simply reports failure; Cmd-Shift-4 is right there.
# svc_net is Ethernet on a board that is not here.
list(FILTER SVC_SRC EXCLUDE REGEX "svc_net/svc_net\\.c$")
# net_hosted is an esp_netif bound to the co-processor's SDIO link, which is two
# things the host has none of. net_stub.c supplies net_hosted_install() instead,
# filling the same seam with a clock -- see the note at the bottom of it.
list(FILTER SVC_SRC EXCLUDE REGEX "svc_net/net_hosted\\.c$")
# AIR's stand-in for the Ethernet API: net_stub.c is the simulator's.
list(FILTER SVC_SRC EXCLUDE REGEX "svc_net/net_air\\.c$")
list(FILTER SVC_SRC EXCLUDE REGEX "svc_netscan/svc_netscan\\.c$")
# svc_vendor is four megabytes over TLS through esp_http_client, which the host
# has no version of. vendor_stub.c stands in with the same sequence of states,
# for the same reason coproc_stub.c does -- see the note at the top of it.
list(FILTER SVC_SRC EXCLUDE REGEX "svc_vendor/svc_vendor\\.c$")

# The radio is the board's; the simulator links the fake instead. Both define
# mesh_phy(), so leaving this out is a duplicate-symbol link error rather than a
# silent wrong choice -- which is the way round it should fail.
list(FILTER MISC_SRC EXCLUDE REGEX "meshtastic/mesh_phy_board\\.c$")

# tools/apps/build-app.py builds an app for the simulator with the flags the
# simulator's own sources get, read from compile_commands.json.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
add_executable(aether_sim
    main_sim.c os_ui_sim.c board_sim.c net_stub.c netscan_stub.c lan_live.c os_store_sim.c http_sim.c
    shims/idf_shim.c shims/nvs_shim.c shims/sdpath.c wifi_stub.c
    coproc_stub.c vendor_stub.c update_stub.c
    ${LVGL_SRC_ALL} ${APP_SRC} ${OS_SRC} ${SVC_SRC} ${MISC_SRC}
    audio_sim.c infrared_sim.c walkie_sim.c fm_sim.c fm_air.c
    gsm_air.c nb_air.c radio_sim.c ${ROOT}/components/board/board_radio_calc.c
    ${IR_PROTOCOLS} ${ROOT}/components/infrared/ir_codec.c ${ROOT}/components/infrared/ir_file.c ${ROOT}/components/infrared/ir_assets.c ${IR_ASSETS_HEADER})

# The Mac's camera, through AVFoundation — SDL2 has no video capture. Apple
# only; elsewhere board_sim.c's stub stands and the viewfinder stays blank.
if(APPLE)
    target_sources(aether_sim PRIVATE camera_sim.m)
    target_link_libraries(aether_sim PRIVATE
        "-framework AVFoundation" "-framework CoreMedia" "-framework CoreVideo"
        "-framework Foundation"
        # board_jpeg_encode_rgb565 lives in the same file: the camera and the
        # screenshot both need an encoder, and ImageIO is the one macOS ships.
        "-framework ImageIO" "-framework CoreGraphics")
    set_source_files_properties(camera_sim.m PROPERTIES
        COMPILE_FLAGS "-fobjc-arc")
endif()
find_package(CURL REQUIRED)
find_package(ZLIB REQUIRED)
# The tile fetcher is real here, so it needs a real HTTP client. macOS ships
# libcurl with TLS; the device uses esp_http_client and its own bundle.
target_link_libraries(aether_sim PRIVATE CURL::libcurl)
target_link_libraries(aether_sim PRIVATE ZLIB::ZLIB)

add_dependencies(aether_sim lvconf)

# Offline Sub-GHz analysis runs the actual protocol decoders on the host too.
# Chip/RMT/SPI sources remain excluded; board_sim still owns the radio fixture.
include(${ROOT}/components/flipper_subghz/protocol_sources.cmake)
include(${ROOT}/components/flipper_core/format_sources.cmake)
set(SUBGHZ_HOST_SRCS
    ${ROOT}/components/flipper_subghz/flipper_subghz_decode.c
    ${ROOT}/components/flipper_subghz/flipper_subghz_file.c
    ${ROOT}/components/flipper_subghz/flipper_subghz_protocol_defs.c
    ${ROOT}/components/flipper_subghz/flipper_subghz_stubs.c
    ${ROOT}/components/flipper_core/flipper_furi_string.c
    ${ROOT}/components/flipper_core/flipper_storage.c
    ${FLIPPER_SUBGHZ_PROTOCOL_SRCS} ${FLIPPER_FORMAT_SRCS})
target_sources(aether_sim PRIVATE flipper_host.c ${SUBGHZ_HOST_SRCS})
target_include_directories(aether_sim PRIVATE
    ${ROOT}/components/flipper_subghz/shim
    ${ROOT}/components/flipper_core/shim
    ${FLIPPER_SUBGHZ}/.. ${FLIPPER_SUBGHZ} ${FLIPPER_SUBGHZ}/subghz
    ${FLIPPER_SUBGHZ}/drivers ${FLIPPER_SUBGHZ}/mlib)
set_source_files_properties(${ROOT}/components/flipper_subghz/flipper_subghz_file.c
    ${FLIPPER_SUBGHZ_PROTOCOL_SRCS} ${FLIPPER_FORMAT_SRCS}
    PROPERTIES COMPILE_OPTIONS
        "-w;-std=gnu2x;-D_ATTRIBUTE(x)=__attribute__(x);-Dmalloc=flipper_core_alloc;-include;${ROOT}/components/flipper_core/shim/furi.h;-include;string.h;-include;stdio.h")

# Native NFC file models run unchanged in the simulator.
include(${ROOT}/components/flipper_nfc/file_sources.cmake)
target_sources(aether_sim PRIVATE ${ROOT}/components/flipper_nfc/flipper_nfc_file.c
    ${ROOT}/components/flipper_nfc/flipper_nfc_passport.c
    ${ROOT}/components/flipper_nfc/flipper_keys_dict.c
    ${ROOT}/components/flipper_nfc/flipper_nfc_profile_keys.c
    ${ROOT}/components/flipper_nfc/flipper_nfc_felica.c
    ${ROOT}/components/flipper_nfc/flipper_nfc_ul_unlock.c
    ${ROOT}/components/flipper_nfc/flipper_nfc_magic_data.c
    ${ROOT}/components/flipper_nfc/flipper_nfc_magic_gen2.c ${FLIPPER_NFC_MODEL_SRCS})
target_include_directories(aether_sim PRIVATE
    ${ROOT}/components/flipper_nfc/include ${ROOT}/components/flipper_nfc/shim ${ROOT}/components/app_nfc
    ${FLIPPER_NFC_LIB} ${FLIPPER_NFC_LIB}/..)
set_source_files_properties(${FLIPPER_NFC_MODEL_SRCS} PROPERTIES COMPILE_OPTIONS
    "-w;-Dmalloc=flipper_core_alloc;-include;stdlib.h;-include;${ROOT}/components/flipper_core/shim/furi.h")

set_source_files_properties(${ROOT}/components/flipper_nfc/flipper_nfc_v.c PROPERTIES COMPILE_OPTIONS "")

# The real Helix MP3 decoder -- the same vendored sources the P4 runs, not a
# second decoder chosen for the host. Music's WAV path always worked here; MP3
# hit a stub that returned "no frame" forever, so half the library was silent
# and nothing about ID3, cover art or seeking could be exercised end to end.
#
# The one thing that cannot be shared is real/assembly.h: it knows ARM, RISC-V
# and Xtensa and ends in `#error Unsupported platform`, which is every Mac. The
# force-included shim defines the same primitives in portable C and claims the
# _ASSEMBLY_H guard, so the vendored header preprocesses away when the decoder
# sources reach it. Nothing in managed_components is modified, and the device
# build still takes its own __riscv branch.
set(HELIX ${ROOT}/managed_components/chmorgan__esp-libhelix-mp3/libhelix-mp3)
file(GLOB HELIX_SRC ${HELIX}/*.c ${HELIX}/real/*.c)
target_sources(aether_sim PRIVATE ${HELIX_SRC})
target_include_directories(aether_sim PRIVATE ${HELIX}/pub ${HELIX}/real)
set_source_files_properties(${HELIX_SRC} PROPERTIES COMPILE_OPTIONS
    "-include;${CMAKE_CURRENT_SOURCE_DIR}/shims/helix/assembly.h;-Wno-unused-but-set-variable;-Wno-unused-variable")

# mbedTLS, for the two Meshtastic ciphers.
#
# Taken from the ESP-IDF checkout rather than from Homebrew, so the simulator
# encrypts with the SAME implementation the firmware compiles -- a lookalike
# would make "it decodes in the simulator" mean nothing about the device. Still
# a list rather than a glob: this is two ciphers and a curve, not a TLS stack,
# and a glob would quietly pull in the whole handshake the day someone touched
# it.
#
# The second group is mesh_pkc's: X25519 (ecp + bignum) for the shared secret,
# SHA-256 to derive the key from it, and AES-CCM to use it. It was added with
# mesh_pkc.c and not here, which broke the simulator build for anyone who
# reconfigured -- the stale object in an existing build directory kept linking,
# so the breakage was invisible to whoever already had one.
#
# aesce.c is the ARM crypto-extension path, needed on Apple silicon, and aesni.c
# the x86-64 one, needed on a Linux PC (CI); the RISC-V target takes the
# software path in the same file. Each compiles to nothing on the other
# architectures. All are AES-128; test/host/test_mesh_crypt.c pins whichever one is linked to the NIST
# vector, so the two cannot drift apart unnoticed.
if(NOT DEFINED ENV{IDF_PATH})
    set(IDF_ROOT "$ENV{HOME}/.espressif/v5.5.5/esp-idf")
else()
    set(IDF_ROOT "$ENV{IDF_PATH}")
endif()
set(MBEDTLS_DIR ${IDF_ROOT}/components/mbedtls/mbedtls)
if(NOT EXISTS ${MBEDTLS_DIR}/library/aes.c)
    message(FATAL_ERROR
        "mbedTLS not found at ${MBEDTLS_DIR}. The Meshtastic channel cipher "
        "needs it. Set IDF_PATH, or install ESP-IDF 5.5.5 -- see the README.")
endif()
set(MBEDTLS_SRC
    ${MBEDTLS_DIR}/library/aes.c
    ${MBEDTLS_DIR}/library/platform_util.c
    ${MBEDTLS_DIR}/library/ccm.c
    ${MBEDTLS_DIR}/library/cipher.c
    ${MBEDTLS_DIR}/library/cipher_wrap.c
    ${MBEDTLS_DIR}/library/constant_time.c
    ${MBEDTLS_DIR}/library/sha256.c
    ${MBEDTLS_DIR}/library/sha1.c
    ${MBEDTLS_DIR}/library/ecp.c
    ${MBEDTLS_DIR}/library/ecp_curves.c
    ${MBEDTLS_DIR}/library/bignum.c
    ${MBEDTLS_DIR}/library/bignum_core.c
    ${MBEDTLS_DIR}/library/platform.c)
# cipher_wrap.c is a table of every cipher the config enables, and it names all
# of them whether or not anything calls them. The device builds against
# ESP-IDF's trimmed mbedTLS config; reproducing that config here by hand is the
# drift hazard sim/README.md (The one rule) is about, so instead we compile what the stock
# config's table references. Nothing below is reachable from Aether -- only the
# linker ever asks for them.
foreach(opt aesce.c aesni.c bignum_mod.c bignum_mod_raw.c ecp_curves_new.c
            aria.c camellia.c chacha20.c chachapoly.c poly1305.c des.c gcm.c
            cmac.c nist_kw.c)
    if(EXISTS ${MBEDTLS_DIR}/library/${opt})
        list(APPEND MBEDTLS_SRC ${MBEDTLS_DIR}/library/${opt})
    endif()
endforeach()
target_sources(aether_sim PRIVATE ${MBEDTLS_SRC})
set_source_files_properties(${MBEDTLS_SRC} PROPERTIES COMPILE_OPTIONS "-w")
# The rest of it, for an app's TLS (os_appload/appload_tls.c). A library of its
# own, so what Meshtastic needs stays the list above.
file(GLOB MBEDTLS_REST ${MBEDTLS_DIR}/library/*.c)
list(REMOVE_ITEM MBEDTLS_REST ${MBEDTLS_SRC})
add_library(aether_mbedtls_rest STATIC ${MBEDTLS_REST})
target_compile_options(aether_mbedtls_rest PRIVATE -w)
# And ESP-IDF's HTTP parser, for os_request and os_ws.
target_sources(aether_mbedtls_rest PRIVATE ${IDF_ROOT}/components/http_parser/http_parser.c)
target_include_directories(aether_sim PRIVATE ${IDF_ROOT}/components/http_parser)
target_include_directories(aether_mbedtls_rest PRIVATE ${MBEDTLS_DIR}/include ${MBEDTLS_DIR}/library)
target_link_libraries(aether_sim PRIVATE aether_mbedtls_rest)
target_include_directories(aether_sim PRIVATE
    ${MBEDTLS_DIR}/include ${MBEDTLS_DIR}/library)

target_include_directories(aether_sim PRIVATE
    ${I18N_OUT}
    ${CMAKE_BINARY_DIR}
    ${ROOT}/components/infrared/shim
    ${ROOT}/libraries/flipper-infrared/encoder_decoder
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/shims
    ${ROOT}/managed_components/lvgl__lvgl
    ${ROOT}/managed_components/lvgl__lvgl/src
    ${SDL2_INCLUDE_DIRS})
# Every component's include/, including the ones whose sources were filtered
# out above -- their headers are still the API the rest of the OS compiles
# against.
file(GLOB COMPONENT_DIRS ${ROOT}/components/*)
foreach(d ${COMPONENT_DIRS})
    if(IS_DIRECTORY ${d}/include)
        target_include_directories(aether_sim PRIVATE ${d}/include)
    endif()
endforeach()
# libopendroneid is vendored upstream and keeps its own layout, so it is not
# under an include/ directory and the loop above cannot find it.
target_include_directories(aether_sim PRIVATE ${ROOT}/components/odid/libopendroneid)
# codes keeps its internals (the Galois field) out of include/, so the sources
# that use them need the component root as well as its public header.
target_include_directories(aether_sim PRIVATE ${ROOT}/components/codes)
# The radio API's caps and filter tables (board_radio_calc.c), which name the
# LR2021's filter codes from Semtech's driver header.
target_include_directories(aether_sim PRIVATE ${ROOT}/components/board
    ${ROOT}/libraries/usp_cpp_bus_driver/third_party/usp/smtc_rac_lib/radio_drivers/lr20xx_driver/inc)
# os_rf's wM-Bus decoder (os_rf_wmbus.h), which radio_sim.c puts frames on the
# wire for.
target_include_directories(aether_sim PRIVATE ${ROOT}/components/os_rf)
# The LR2021's FM receiver (fm_rx.h), which walkie_sim.c runs as the chip does.
target_include_directories(aether_sim PRIVATE ${ROOT}/components/board/pram)

# SHELL: keeps CMake from deduplicating the two identical -include flags and
# leaving the second path stranded as an input file.
target_compile_options(aether_sim PRIVATE
    "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/sdkconfig_lv.h"
    "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/shims/sdpath.h"
    -Wall -Wno-unused-parameter -Wno-sign-compare -g -O1)
target_link_libraries(aether_sim PRIVATE ${SDL2_LIBRARIES} m pthread)
target_link_directories(aether_sim PRIVATE ${SDL2_LIBRARY_DIRS})

add_dependencies(aether_sim aether_i18n)

# os_appload's API table, generated from sdk/api_symbols.csv. The simulator's
# carries only the names: the host's dynamic linker resolves an app here, so the
# executable exports its symbols, and the loader still says which name an app
# imports that the API does not have.
set(APPLOAD_INC ${CMAKE_BINARY_DIR}/appload_api.inc)
add_custom_command(OUTPUT ${APPLOAD_INC}
    COMMAND python3 ${ROOT}/tools/apps/gen-api-table.py ${ROOT}/sdk/api_symbols.csv
        ${ROOT}/sdk/include/aether/app.h ${APPLOAD_INC} --names-only
    DEPENDS ${ROOT}/sdk/api_symbols.csv ${ROOT}/sdk/include/aether/app.h ${ROOT}/tools/apps/gen-api-table.py
    COMMENT "appload: API table" VERBATIM)
add_custom_target(appload_api DEPENDS ${APPLOAD_INC})
add_dependencies(aether_sim appload_api)
target_sources(aether_sim PRIVATE filesvc_sim.c)
target_include_directories(aether_sim PRIVATE ${ROOT}/components/os_filesvc)
target_sources(aether_sim PRIVATE appload_sim.c ${ROOT}/components/aeapp/aeapp_sig.cpp)
set(APPLOAD_KEYS_INC ${CMAKE_BINARY_DIR}/appload_keys.inc)
add_custom_command(OUTPUT ${APPLOAD_KEYS_INC}
    COMMAND python3 ${ROOT}/tools/apps/gen-keys.py ${ROOT}/components/os_appload/trusted_keys.txt ${APPLOAD_KEYS_INC}
    DEPENDS ${ROOT}/components/os_appload/trusted_keys.txt ${ROOT}/tools/apps/gen-keys.py
    COMMENT "appload: trusted keys" VERBATIM)
add_custom_target(appload_keys DEPENDS ${APPLOAD_KEYS_INC})
add_dependencies(aether_sim appload_keys)
target_include_directories(aether_sim PRIVATE ${ROOT}/sdk/include ${ROOT}/components/os_appload)
set_target_properties(aether_sim PROPERTIES ENABLE_EXPORTS ON)
# dladdr() and Dl_info (appload_tests.inc, in main_sim.c): glibc declares them
# only for _GNU_SOURCE defined before the first system header, and the forced
# -include headers above come before any line of the file.
set_source_files_properties(main_sim.c PROPERTIES COMPILE_DEFINITIONS _GNU_SOURCE)

# Lets code tell a host build from the firmware -- used by temporary probes.
target_compile_definitions(aether_sim PRIVATE AETHER_SIM
    AETHER_NFC_ASSET_DIR="${ROOT}/libraries/flipper-nfc/assets")

set_source_files_properties(lan_live.c PROPERTIES COMPILE_DEFINITIONS
    "AETHER_LAN_BRIDGE_PATH=\"${CMAKE_CURRENT_SOURCE_DIR}/lan_bridge.py\"")

# The live LAN bridge parses the same NetBIOS, DNS-SD and SSDP bytes as P4.
add_library(aether_discovery_wire SHARED ../components/svc_netscan/discovery_wire.c)

target_compile_definitions(aether_sim PRIVATE AETHER_DISCOVERY_WIRE_PATH="$<TARGET_FILE:aether_discovery_wire>")
add_dependencies(aether_sim aether_discovery_wire)

target_compile_definitions(aether_sim PRIVATE AETHER_NET_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../test/host/fixtures/net-discovery.json")

# The same verbatim XEdDSA backend and protocol wrapper as the device.
set(MESH_CRYPTO_ROOT ${ROOT}/libraries/meshtastic-crypto)
target_sources(aether_sim PRIVATE ${ROOT}/components/meshtastic/mesh_sign.cpp)
target_include_directories(aether_sim PRIVATE ${MESH_CRYPTO_ROOT})
foreach(unit XEdDSA Ed25519 Curve25519 SHA512 Hash Crypto BigNumberUtil)
    target_sources(aether_sim PRIVATE ${MESH_CRYPTO_ROOT}/${unit}.cpp)
endforeach()
