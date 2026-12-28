idf_component_register(
    SRCS "app_espectro.c" "espectro_nets.c" "espectro_subghz.c" "espectro_zoom.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES os_words os_box
    REQUIRES svc_net os_label os_tabs os_palette os_chips os_fmt assets lvgl__lvgl os_core os_i18n os_metrics os_modal os_power board rfscan_acc spec_acc esp_timer scan_table svc_scan svc_sdr os_ui
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
