idf_component_register(
    SRCS "svc_air.c"
    INCLUDE_DIRS "include"
    REQUIRES air868 adsb board os_svc svc_adsb
)
