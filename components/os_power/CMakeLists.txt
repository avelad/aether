idf_component_register(
    SRCS "os_power.c" "os_pwrbtn.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl os_ui board esp_timer nvs_flash os_powermenu esp_driver_gpio
)
