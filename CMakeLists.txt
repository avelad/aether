# Aether — application OS for the LILYGO T-Display-P4 family (target: esp32p4).
#
# Build per target with the wrapper (recommended):
#   ./build.sh t_display_p4        # V1.0 base board (AMOLED/TFT)
#   ./build.sh t_display_p4_v2     # V2.0 base board
#   ./build.sh t_display_p4_air    # AIR board
#
# or manually:
#   idf.py -B build_t_display_p4 \
#     -D SDKCONFIG=sdkconfig.t_display_p4 \
#     -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.t_display_p4" \
#     set-target esp32p4 build
cmake_minimum_required(VERSION 3.16)

set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/components")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# IDF's main component links every discovered component in a normal build.
# A minimal AIR build follows main's explicit REQUIRES instead.
if(SDKCONFIG MATCHES "sdkconfig.t_display_p4_air$")
    idf_build_set_property(MINIMAL_BUILD ON)
endif()
project(aether)
