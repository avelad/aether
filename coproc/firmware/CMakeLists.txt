# Aether's co-processor firmware. ONE TREE, and the chip is a build target:
# esp32c6 on the base board, esp32c5 on the AIR. Not a fork -- see
# docs/ARCHITECTURE.md §11.
cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(aether_coproc)
