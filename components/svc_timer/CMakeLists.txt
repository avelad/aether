idf_component_register(
    SRCS "svc_timer.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_timer os_audio os_haptic os_i18n os_notify os_power os_ui
)
