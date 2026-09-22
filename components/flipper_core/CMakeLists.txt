# The Furi core shim: the half of Flipper's OS layer that has nothing to do with
# which chip is being driven. Both ports stand on it -- flipper_nfc (ST25R3916)
# and flipper_subghz (CC1101) -- which is why it is its own component rather
# than living inside whichever port was written first.
#
# What is here: FreeRTOS-backed threads, per-thread flags, mutexes and delays;
# FuriString; the RNG; the generic GPIO shim with its chip-select sentinels; and
# furi_crash_impl. What is NOT here: anything that knows a register map, a bus
# or a protocol. See docs/FLIPPER-NFC-PORT.md and docs/SUBGHZ-PORT.md.
# THE FILE FORMAT LIVES HERE TOO, and the reason is a link error waiting to
# happen. `.sub` is FlipperFormat; every sub-GHz protocol's serialize and
# deserialize is written against it and SubGhzTransmitter is constructed from
# one. The NFC port carried link-only stubs for the same symbols, so the moment
# the real implementation arrived the two collided. One copy, in the component
# both ports already stand on, is the answer.
#
# The vendored copy sits under libraries/flipper-subghz because that tree's
# script maintains it -- sub-GHz is what forced the dependency. Nothing in
# these files knows anything about a radio.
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

idf_component_register(
    SRCS "flipper_furi.c"
         "flipper_furi_string.c"
         "flipper_furi_hal.c"
         "flipper_furi_crash.c"
         "flipper_storage.c"
         ${FLIPPER_FORMAT_SRCS}
    # Public on purpose: <furi.h>, <furi_string.h>, <furi_hal_gpio.h>,
    # <furi_hal_spi.h>, <core/check.h>, <furi/furi.h>, <storage/storage.h> are
    # what the vendored trees in both ports include. The two library dirs are
    # public for the same reason: upstream spells the format
    # <lib/flipper_format/flipper_format.h> and the streams
    # <toolbox/stream/stream.h>.
    INCLUDE_DIRS "shim" "${FLIPPER_LIB}/.." "${FLIPPER_LIB}"
    REQUIRES esp_driver_gpio esp_rom
)

# Upstream's C is not ours to hold to our warnings, and it is compiled against
# an allocator that zeroes -- the same promise flipper_subghz relies on, and for
# the same reason (see that component's CMakeLists).
set_source_files_properties(
    ${FLIPPER_FORMAT_SRCS}
    # -include: the stream sources reach for furi_assert, MIN/MAX, memcpy and
    # printf without including anything that declares them -- on a Flipper those
    # arrive through a prefix header. GCC 14 makes an implicit declaration a hard
    # error even under -w, so hand them the three headers up front.
    PROPERTIES COMPILE_OPTIONS
        "-w;-Dmalloc=flipper_core_alloc;-include;${CMAKE_CURRENT_LIST_DIR}/shim/furi.h;-include;string.h;-include;stdio.h"
    DIRECTORY "${CMAKE_CURRENT_LIST_DIR}")
