idf_component_register(
    SRCS "os_update.c"
    INCLUDE_DIRS "include"
    REQUIRES fw_image
    PRIV_REQUIRES coproc svc_scan os_svc os_busy os_i18n os_notify board assets lvgl__lvgl nvs_flash
                  app_update esp_app_format mbedtls
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
