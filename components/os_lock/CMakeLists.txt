idf_component_register(
    SRCS "os_lock.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl os_ui os_power os_setup nvs_flash
)
