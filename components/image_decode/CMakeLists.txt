idf_component_register(
    SRCS "png_decode.c" "jpeg_progressive.c" "image_file.c" "image_jobs.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl__lvgl esp_rom freertos heap board esp_driver_ppa
)
