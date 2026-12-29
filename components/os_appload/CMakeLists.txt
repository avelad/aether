# Apps from the microSD (os_appload.h). The export table is generated from
# sdk/api_symbols.csv, so the firmware and the SDK cannot disagree on it.
set(APPLOAD_SDK "${CMAKE_CURRENT_LIST_DIR}/../../sdk")
set(APPLOAD_API_INC "${CMAKE_CURRENT_BINARY_DIR}/appload_api.inc")
idf_component_register(
    SRCS "os_appload.c" "appload_manifest.c" "appload_caps.c" "appload_track.c" "appload_api.c" "appload_data.c"
         "appload_location.c" "appload_http.c" "appload_net.c" "appload_tls.c" "appload_ping.c" "appload_serving.c"
         "appload_web.c" "appload_request.c" "appload_ws.c" "appload_wsframe.c" "appload_server.c" "appload_conn.c" "appload_lan.c"
         "appload_map.c" "appload_mapfile.c"
         "appload_elf.c" "appload_exec.c"
    INCLUDE_DIRS "include" "${APPLOAD_SDK}/include"
    PRIV_INCLUDE_DIRS "${CMAKE_CURRENT_BINARY_DIR}"
    REQUIRES lvgl__lvgl
    PRIV_REQUIRES os_copy os_dropdown os_field os_item os_notice os_slider os_switch os_button os_words os_box os_confirm os_label os_loading os_tabs aeapp assets board esp_mm esp_psram image_decode esp_timer http_parser lwip mbedtls nvs_flash os_chips os_core os_empty os_fetch os_fm os_fmt os_i18n os_input os_modal
                  os_notify os_palette os_power os_rf os_signal os_storage os_svc os_ui svc_gnss svc_net svc_netscan espressif__elf_loader
)
add_custom_command(OUTPUT "${APPLOAD_API_INC}"
    COMMAND python3 "${CMAKE_SOURCE_DIR}/tools/apps/gen-api-table.py" "${APPLOAD_SDK}/api_symbols.csv"
            "${APPLOAD_SDK}/include/aether/app.h" "${APPLOAD_API_INC}"
    DEPENDS "${CMAKE_SOURCE_DIR}/tools/apps/gen-api-table.py" "${APPLOAD_SDK}/api_symbols.csv"
            "${APPLOAD_SDK}/include/aether/app.h")
# The publishers' keys a package must be signed by (trusted_keys.txt).
set(APPLOAD_KEYS_INC "${CMAKE_CURRENT_BINARY_DIR}/appload_keys.inc")
add_custom_command(OUTPUT "${APPLOAD_KEYS_INC}"
    COMMAND python3 "${CMAKE_SOURCE_DIR}/tools/apps/gen-keys.py" "${CMAKE_CURRENT_LIST_DIR}/trusted_keys.txt"
            "${APPLOAD_KEYS_INC}"
    DEPENDS "${CMAKE_SOURCE_DIR}/tools/apps/gen-keys.py" "${CMAKE_CURRENT_LIST_DIR}/trusted_keys.txt")
add_custom_target(appload_api DEPENDS "${APPLOAD_API_INC}" "${APPLOAD_KEYS_INC}")
add_dependencies(${COMPONENT_LIB} appload_api)
# The table declares C library functions as bare chars to take their
# addresses; without builtins the compiler has no prototype to compare them to.
set_source_files_properties(appload_api.c PROPERTIES COMPILE_OPTIONS "-fno-builtin")

# elf_loader allocates code through esp_elf_malloc/esp_elf_free; the wrap sends
# it to an executable alias of PSRAM (appload_exec.c) without editing it. The
# -u pulls the wrappers in whichever order the archives end up on the line.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_elf_malloc" "-Wl,--wrap=esp_elf_free"
    "-Wl,-u,__wrap_esp_elf_malloc" "-Wl,-u,__wrap_esp_elf_free")

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
