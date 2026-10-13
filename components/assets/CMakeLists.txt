idf_component_register(
    SRCS "aether_font_16.c" "aether_font_20.c" "aether_font_26.c" "aether_font_32.c" "aether_display_20.c" "aether_display_28.c" "aether_display_48.c" "aether_display_64.c" "aether_digits_88.c"
         "aether_icons_40.c" "aether_icons_28.c" "aether_icons_20.c" "aether_keys_28.c" "aether_keys_18.c"
         "aether_emoji.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl
)
