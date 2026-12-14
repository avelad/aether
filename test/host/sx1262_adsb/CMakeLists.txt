# antirez/sx1262-adsb's decoder on the host (libraries/sx1262-adsb, vendored
# verbatim): its replay tool, built as upstream builds it, for upstream's own
# recordings check (host/check.sh). Run by test/host/run_sx1262_adsb.sh.
cmake_minimum_required(VERSION 3.16)
project(sx1262_adsb_replay C ASM)
set(SX ${CMAKE_CURRENT_LIST_DIR}/../../../libraries/sx1262-adsb)
include(${SX}/models/assets.cmake)
add_executable(replay ${SX}/host/replay.c ${SX}/main/decoder.c "${assets}")
target_include_directories(replay PRIVATE ${SX}/main)
target_link_libraries(replay PRIVATE m)
