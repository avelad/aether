# Pure C: Mode S / ADS-B decoding and the aircraft table. No ESP-IDF, no
# LVGL -- test/host/test_adsb.c builds these same files on the host.
idf_component_register(
    SRCS "adsb.c" "adsb_table.c" "adsb_country.c" "adsb_db.c"
    INCLUDE_DIRS "include"
)
