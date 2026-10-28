# Aether's co-processor firmware. ONE TREE, and the chip is a build target:
# esp32c6 on the base board, esp32c5 on the AIR. Not a fork -- see
# docs/ARCHITECTURE.md §11.
# rid_link is SHARED WITH THE P4, not copied. It is pure C on buffers -- no
# SDIO, no FreeRTOS, no board -- precisely so both chips can frame and check a
# message the same way, and it is host-tested without either of them. A second
# implementation here would be two protocols that agree until they do not.
# Only rid_link, by symlink -- pointing EXTRA_COMPONENT_DIRS at Aether's whole
# components/ drags in every one of them, and the co-processor has no use for
# a LittleFS store or an LVGL app.
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/components")

cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
# Its own version.txt; a development build names the last commit that touched
# what is compiled into it, the shared components included.
include("${CMAKE_CURRENT_LIST_DIR}/../../cmake/aether_version.cmake")
aether_version("${CMAKE_CURRENT_LIST_DIR}/version.txt"
               coproc/firmware components/rid_link components/odid)
project(aether_coproc)
