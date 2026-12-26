# Broadcast FM radio, for apps (os_fm.h, API 1.7).
idf_component_register(
    SRCS "os_fm.c" "fm_demod.c" "fm_rds.c"
    INCLUDE_DIRS "include"
    REQUIRES board
    PRIV_REQUIRES os_audio os_nowplaying
)
# The demodulator runs on every sample the radio hands over.
set_source_files_properties(fm_demod.c PROPERTIES COMPILE_OPTIONS "-O3;-fno-math-errno")
