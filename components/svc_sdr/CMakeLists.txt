idf_component_register(
    SRCS "svc_sdr.c"
    INCLUDE_DIRS "include"
    REQUIRES board spec_acc
    PRIV_REQUIRES coproc rid_link sdr_dsp svc_scan os_svc os_update esp_timer
)
