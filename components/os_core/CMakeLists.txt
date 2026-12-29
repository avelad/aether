idf_component_register(
    SRCS "os_core.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES os_confirm os_box
    REQUIRES os_label os_palette os_fmt os_svc lvgl__lvgl os_metrics os_modal os_ui os_notify os_input os_ctrl os_time board svc_gnss svc_adsb svc_scan svc_trackers svc_net os_update os_power nvs_flash vendor_db
)
