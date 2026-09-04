idf_component_register(
    SRCS "svc_alarms.c"
    INCLUDE_DIRS "include"
    REQUIRES alarm_sched os_store os_notify os_nowplaying os_audio os_haptic os_power os_i18n board nvs_flash esp_timer
)
