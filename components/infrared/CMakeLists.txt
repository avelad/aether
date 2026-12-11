if(NOT SDKCONFIG MATCHES "sdkconfig.t_display_p4_air$")
    idf_component_register()
    return()
endif()
set(IR_VENDOR "${CMAKE_CURRENT_LIST_DIR}/../../libraries/flipper-infrared")
file(GLOB_RECURSE IR_PROTOCOLS "${IR_VENDOR}/encoder_decoder/*.c")
set(IR_ASSETS_HEADER "${CMAKE_CURRENT_BINARY_DIR}/infrared_assets.inc")
idf_component_register(SRCS "ir_codec.c" "ir_file.c" "ir_assets.c" ${IR_PROTOCOLS}
    INCLUDE_DIRS "include" "${IR_VENDOR}/encoder_decoder"
    PRIV_INCLUDE_DIRS "shim" "${CMAKE_CURRENT_BINARY_DIR}"
    REQUIRES flipper_core)
add_custom_command(OUTPUT "${IR_ASSETS_HEADER}"
    COMMAND python3 "${CMAKE_SOURCE_DIR}/tools/gen-infrared-assets.py" "${IR_VENDOR}/assets" "${IR_VENDOR}/UPSTREAM.md" "${IR_ASSETS_HEADER}"
    DEPENDS "${CMAKE_SOURCE_DIR}/tools/gen-infrared-assets.py" "${IR_VENDOR}/UPSTREAM.md" "${IR_VENDOR}/assets/tv.ir" "${IR_VENDOR}/assets/audio.ir" "${IR_VENDOR}/assets/projector.ir" "${IR_VENDOR}/assets/ac.ir")
add_custom_target(infrared_assets DEPENDS "${IR_ASSETS_HEADER}")
add_dependencies(${COMPONENT_LIB} infrared_assets)
set_source_files_properties(${IR_PROTOCOLS} PROPERTIES COMPILE_OPTIONS
    "-w;-Dmalloc=flipper_core_alloc;-include;${CMAKE_CURRENT_LIST_DIR}/upstream_alloc.h")
