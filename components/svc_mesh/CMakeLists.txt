idf_component_register(
    SRCS "svc_mesh.c"
    INCLUDE_DIRS "include"
    REQUIRES meshtastic board svc_gnss os_notify os_svc os_i18n nvs_flash esp_timer
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
