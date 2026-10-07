idf_component_register(
    SRCS "svc_alarms.c"
    INCLUDE_DIRS "include"
    REQUIRES alarm_sched os_store os_ring board nvs_flash esp_timer
)
