idf_component_register(
    SRCS "traffic.c" "traffic_rid.c" "traffic_adsb.c" "traffic_868.c"
    INCLUDE_DIRS "include"
    REQUIRES os_label os_loading os_ui os_tabs os_palette os_chips os_fmt os_signal os_air_marker os_power os_empty os_metrics os_modal os_notify os_svc app_maps assets lvgl__lvgl
    PRIV_REQUIRES os_copy os_item os_notice os_slider os_switch os_button os_words os_box
             os_core os_i18n board svc_adsb svc_air svc_gnss svc_scan adsb rid_table odid
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
