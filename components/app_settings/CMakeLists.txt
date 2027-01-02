set(SETTINGS_SOURCE "app_settings.c")
set(SETTINGS_VOLUME_REQUIRES)
set(SETTINGS_USB_SOURCE)
# The LoRa antenna selector is V1's alone (settings_internal.h).
set(SETTINGS_ANTENNA_SOURCE)
if(NOT SDKCONFIG MATCHES "sdkconfig.t_display_p4_(v2|air)$")
    list(APPEND SETTINGS_ANTENNA_SOURCE "settings_antenna.c")
endif()
if(SDKCONFIG MATCHES "sdkconfig.t_display_p4_v2$")
    list(APPEND SETTINGS_USB_SOURCE "settings_usb.c")
endif()
if(SDKCONFIG MATCHES "sdkconfig.t_display_p4_(v2|air)$")
    set(SETTINGS_SOURCE "app_settings_volume.c")
    list(APPEND SETTINGS_VOLUME_REQUIRES os_label os_confirm os_loading os_volume)
endif()
idf_component_register(
    SRCS ${SETTINGS_SOURCE} ${SETTINGS_USB_SOURCE} ${SETTINGS_ANTENNA_SOURCE} "settings_net.c" "settings_radios.c" "settings_vendor.c" "settings_aircraft.c" "settings_control.c" "settings_personal.c" "settings_layout.c" "settings_ble.c" "settings_filesvc.c"
    INCLUDE_DIRS "include"
    REQUIRES os_notice os_chips os_fmt os_metrics os_palette os_signal os_ctrl ${SETTINGS_VOLUME_REQUIRES} os_codeinfo os_clipboard svc_vendor svc_adsb svc_air svc_scan svc_mesh os_modal os_storage app_contacts svc_calendar meshtastic os_store codes os_codeview os_input vendor_db scan_table os_svc os_setup assets lvgl__lvgl os_core os_power os_kbdled os_ui os_i18n os_input os_lock os_time os_haptic os_audio svc_net svc_gnss svc_tiles app_launcher board nvs_flash esp_system esp_app_format os_magcal os_appload os_filesvc
    PRIV_REQUIRES os_confirm os_loading os_copy os_dropdown os_field os_item os_slider os_notify os_switch os_button os_words os_box
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
