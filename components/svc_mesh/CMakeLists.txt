idf_component_register(
    SRCS "svc_mesh.c"
    INCLUDE_DIRS "include"
    REQUIRES os_fmt os_store os_time os_power os_ui meshtastic board svc_gnss os_notify os_svc os_i18n nvs_flash esp_timer
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
