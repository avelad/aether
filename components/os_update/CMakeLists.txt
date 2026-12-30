idf_component_register(
    SRCS "os_update.c" "os_update_net.c"
    INCLUDE_DIRS "include"
    REQUIRES os_fmt fw_image
    PRIV_REQUIRES coproc svc_scan os_svc os_busy os_i18n os_notify os_ui board assets lvgl__lvgl nvs_flash
                  app_update esp_app_format mbedtls esp_http_client svc_net os_storage
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
