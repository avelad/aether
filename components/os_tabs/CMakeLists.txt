idf_component_register(
    SRCS "os_tabs.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl
    PRIV_REQUIRES assets os_metrics os_palette
)
