if(CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
    idf_component_register(SRCS "os_kbdled_air.c" INCLUDE_DIRS "include")
else()
    idf_component_register(
        SRCS "os_kbdled.c" "os_kbdled_policy.c"
        INCLUDE_DIRS "include"
        REQUIRES board os_power esp_timer nvs_flash
    )
endif()
