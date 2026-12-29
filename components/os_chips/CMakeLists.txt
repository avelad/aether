idf_component_register(
    SRCS "os_chips.c" "os_sort.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl
    PRIV_REQUIRES os_words os_label os_box nvs_flash assets os_i18n os_metrics os_modal os_palette
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
