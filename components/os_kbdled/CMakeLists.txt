idf_component_register(
    SRCS "os_kbdled.c" "os_kbdled_policy.c"
    INCLUDE_DIRS "include"
    REQUIRES board os_power esp_timer nvs_flash
)
