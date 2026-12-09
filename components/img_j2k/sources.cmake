# OpenJPEG's decoder sources (libraries/openjpeg, untouched), shared by the
# ESP-IDF component, the simulator and the host tests. The JPIP index
# managers, benchmarks and table generators are not part of the library.
set(IMG_J2K_OPENJPEG "${CMAKE_CURRENT_LIST_DIR}/../../libraries/openjpeg/src/lib/openjp2")
set(IMG_J2K_OPENJPEG_SRCS)
foreach(name thread bio cio dwt event ht_dec image invert j2k jp2 mct mqc openjpeg opj_clock pi t1 t2 tcd
        tgt function_list opj_malloc sparse_array)
    list(APPEND IMG_J2K_OPENJPEG_SRCS "${IMG_J2K_OPENJPEG}/${name}.c")
endforeach()
set(IMG_J2K_INCLUDES "${CMAKE_CURRENT_LIST_DIR}/include" "${CMAKE_CURRENT_LIST_DIR}/config" "${IMG_J2K_OPENJPEG}")
# OPJ_STATIC: no dllimport/visibility decoration on the public API.
set(IMG_J2K_DEFINES OPJ_STATIC)
