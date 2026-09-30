idf_component_register(
    SRCS "os_codeinfo.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl os_core os_i18n os_clipboard os_notes_import app_maps app_contacts vcard meshtastic svc_net svc_mesh
)
