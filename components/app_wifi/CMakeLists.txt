idf_component_register(
    SRCS "app_wifi.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES os_notice os_item os_box os_words
    REQUIRES os_label os_loading os_tabs os_palette os_chips os_fmt os_signal os_power os_metrics vendor_db assets lvgl__lvgl os_core os_empty os_i18n svc_net svc_scan scan_metrics scan_table
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
