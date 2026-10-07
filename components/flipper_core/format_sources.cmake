set(FLIPPER_LIB "${CMAKE_CURRENT_LIST_DIR}/../../libraries/flipper-subghz/lib")
set(FLIPPER_FORMAT_SRCS
    "${FLIPPER_LIB}/flipper_format/flipper_format.c"
    "${FLIPPER_LIB}/flipper_format/flipper_format_stream.c"
    "${FLIPPER_LIB}/toolbox/stream/stream.c"
    "${FLIPPER_LIB}/toolbox/stream/stream_cache.c"
    "${FLIPPER_LIB}/toolbox/stream/string_stream.c"
    "${FLIPPER_LIB}/toolbox/stream/file_stream.c"
    "${FLIPPER_LIB}/toolbox/stream/buffered_file_stream.c"
    "${FLIPPER_LIB}/toolbox/hex.c"
    "${FLIPPER_LIB}/toolbox/strint.c")
