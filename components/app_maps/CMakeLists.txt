idf_component_register(
    SRCS "app_maps.c" "maps_scale.c" "maps_raster.c" "maps_zoom.c"
    INCLUDE_DIRS "include"
    REQUIRES os_palette os_fmt os_appload os_time os_air_marker os_metrics svc_adsb svc_air adsb meshtastic svc_mesh emoji svc_scan rid_table odid maptile assets lvgl__lvgl os_core os_haptic os_i18n os_power os_ui svc_gnss svc_tiles board image_decode esp_driver_ppa esp_mm pthread nvs_flash
    PRIV_REQUIRES os_switch os_button os_words os_label os_box
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
