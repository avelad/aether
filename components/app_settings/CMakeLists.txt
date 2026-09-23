idf_component_register(
    SRCS "app_settings.c" "settings_net.c" "settings_radios.c" "settings_coproc.c" "settings_vendor.c"
    INCLUDE_DIRS "include"
    REQUIRES coproc os_busy svc_vendor svc_scan svc_mesh os_modal os_storage app_contacts svc_calendar meshtastic os_store codes os_codeview os_input vendor_db scan_table os_svc os_setup assets lvgl__lvgl os_core os_power os_kbdled os_ui os_i18n os_input os_lock os_time os_haptic os_audio svc_net svc_gnss svc_tiles app_launcher board nvs_flash esp_system esp_app_format os_magcal
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
