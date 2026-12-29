idf_component_register(
    SRCS "app_net.c"
    INCLUDE_DIRS "include"
    REQUIRES os_label os_metrics os_tabs os_palette os_fmt assets lvgl__lvgl os_core os_ui os_i18n os_input os_power svc_netscan svc_net
    PRIV_REQUIRES os_copy os_field os_item os_button os_words os_box
)
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
