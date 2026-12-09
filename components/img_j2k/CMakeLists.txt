# JPEG 2000 decoding to RGB565 over OpenJPEG (libraries/openjpeg, BSD-2-Clause).
include(${CMAKE_CURRENT_LIST_DIR}/sources.cmake)
idf_component_register(
    SRCS "img_j2k.c" ${IMG_J2K_OPENJPEG_SRCS}
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "config" "${IMG_J2K_OPENJPEG}")
target_compile_definitions(${COMPONENT_LIB} PRIVATE ${IMG_J2K_DEFINES})
# libraries/openjpeg is third-party and compiled as-is: its diagnostics are
# upstream's (AGENTS.md), so they are silenced for its files only.
set_source_files_properties(${IMG_J2K_OPENJPEG_SRCS} PROPERTIES COMPILE_OPTIONS "-w")
