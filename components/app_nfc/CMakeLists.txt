idf_component_register(
    SRCS "app_nfc.c" "nfc_dict_ui.c" "nfc_file.c" "nfc_shadow.c" "nfc_name.c" "nfc_transit.c" "nfc_ndef.c" "nfc_card_profile.c"
    INCLUDE_DIRS "include"
    REQUIRES os_label os_confirm os_loading os_tabs os_palette os_fmt assets lvgl__lvgl os_core os_i18n os_haptic os_input os_svc os_list os_modal os_ui board nvs_flash flipper_nfc cal_dates
    PRIV_REQUIRES os_copy os_dropdown os_field os_item os_power os_button os_words os_box os_storage
)

# String tables from i18n/<PREFIX>/*.json, regenerated on every build.
include("${CMAKE_SOURCE_DIR}/cmake/aether_i18n.cmake")
aether_i18n_generate(${COMPONENT_LIB})
