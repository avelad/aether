idf_component_register(
    SRCS "svc_calendar.c" "cal_remind.c"
    INCLUDE_DIRS "include"
    REQUIRES ical vcard os_store os_storage os_notify os_core os_lock nvs_flash
)
