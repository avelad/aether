idf_component_register(
    SRCS "app_gpsinfo.c"
    INCLUDE_DIRS "include"
    REQUIRES os_tabs os_palette os_fmt os_signal os_power os_metrics codes os_codeview assets lvgl__lvgl os_core os_i18n os_list svc_gnss board
    PRIV_REQUIRES os_copy os_button os_label
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
