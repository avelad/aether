if(NOT SDKCONFIG MATCHES "sdkconfig.t_display_p4_air$")
    idf_component_register()
    return()
endif()
idf_component_register(SRCS "app_infrared.c" INCLUDE_DIRS "include"
    PRIV_REQUIRES os_box os_item os_field os_switch os_button os_words
    REQUIRES os_label os_confirm os_loading os_chips os_tabs os_palette esp_timer os_fmt assets lvgl__lvgl os_core os_i18n os_input os_modal os_empty os_power svc_infrared)
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
