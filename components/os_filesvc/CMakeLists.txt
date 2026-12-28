# The microSD file service (docs/FILE-SERVICE.md). filesvc_uart.c is the
# device's port; the simulator brings its own (sim/filesvc_sim.c).
idf_component_register(
    SRCS "os_filesvc.c" "filesvc_proto.c" "filesvc_uart.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    REQUIRES lvgl__lvgl
    PRIV_REQUIRES os_metrics os_button os_words os_label os_palette assets board esp_driver_uart esp_timer esp_app_format mbedtls os_appload os_busy os_i18n os_lock os_modal os_power os_ui os_update nvs_flash svc_scan
)

include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
