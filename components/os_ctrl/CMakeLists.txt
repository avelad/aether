set(CTRL_SOURCE "os_ctrl.c")
set(CTRL_VOLUME_REQUIRES)
if(SDKCONFIG MATCHES "sdkconfig.t_display_p4_(v2|air)$")
    set(CTRL_SOURCE "os_ctrl_volume.c")
    list(APPEND CTRL_VOLUME_REQUIRES os_label os_palette os_volume)
endif()
idf_component_register(
    SRCS ${CTRL_SOURCE} "os_ctrl_layout.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES os_slider os_words os_box
    REQUIRES ${CTRL_VOLUME_REQUIRES} assets os_notify os_screenshot lvgl__lvgl os_power os_ui os_audio os_i18n os_nowplaying os_svc svc_gnss svc_air board nvs_flash
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
