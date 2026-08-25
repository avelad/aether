idf_component_register(
    SRCS "app_ble.c"
    INCLUDE_DIRS "include"
    REQUIRES os_power os_empty os_modal svc_trackers ident_cache vendor_db os_notify assets lvgl__lvgl os_core os_haptic os_i18n svc_scan scan_metrics scan_table ble_adv
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
