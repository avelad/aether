set(NOTIFY_SRCS "os_notify.c")
set(NOTIFY_REQUIRES os_label os_metrics os_palette assets lvgl__lvgl os_ui os_audio os_haptic)
if(CONFIG_LILYGO_DEVICE_DRIVER_DEVICE_VERSION_V2 OR
   CONFIG_LILYGO_DEVICE_DRIVER_T_DISPLAY_P4_AIR)
    list(APPEND NOTIFY_SRCS "os_front_led.c" "os_front_led_policy.c")
    list(APPEND NOTIFY_REQUIRES board esp_timer)
endif()
idf_component_register(
    SRCS ${NOTIFY_SRCS}
    INCLUDE_DIRS "include"
    PRIV_REQUIRES os_button os_box
    REQUIRES ${NOTIFY_REQUIRES}
)

