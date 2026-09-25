set(KEYBOARD_APPS)
if(NOT SDKCONFIG MATCHES "sdkconfig.t_display_p4_air$")
    list(APPEND KEYBOARD_APPS app_nfc app_subghz app_espectro)
endif()

idf_component_register(
    SRCS "app_main.c" "coproc_sync.c"
    INCLUDE_DIRS "."
    LDFRAGMENTS "aether_extram.lf"
    REQUIRES os_text coproc vendor_db svc_vendor board os_store os_ui os_core os_power os_kbdled os_audio os_i18n os_notify os_input os_setup os_lock os_time os_haptic os_powermenu svc_net svc_netscan svc_gnss svc_mesh svc_tiles svc_timer svc_alarms svc_calendar nvs_flash app_launcher app_compass app_files app_music app_recorder app_gallery app_camera app_gpsinfo app_level app_maps app_calculator app_calendar app_notes app_contacts app_meshtastic vcard dirfmt ical app_stopwatch app_timer app_alarms scan_metrics scan_table ble_adv svc_scan odid rid_table app_remoteid app_ble ${KEYBOARD_APPS} app_wifi app_net app_settings os_magcal
    EMBED_FILES "coproc_image.bin"
)
