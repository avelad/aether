idf_component_register(
    SRCS "app_ble.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES os_item os_notice os_button os_box os_words
    REQUIRES os_copy os_label os_loading os_palette os_chips os_fmt os_signal os_power os_empty os_modal svc_trackers vendor_db os_notify assets lvgl__lvgl os_core os_i18n svc_scan scan_metrics scan_table ble_adv
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
