idf_component_register(
    SRCS "os_codeinfo.c"
    INCLUDE_DIRS "include"
    REQUIRES os_fmt os_palette os_input assets os_metrics lvgl__lvgl os_core os_i18n os_clipboard os_notes_import app_maps app_contacts vcard app_calendar ical os_time meshtastic svc_net svc_mesh
    PRIV_REQUIRES os_copy os_button os_words os_label os_box
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
