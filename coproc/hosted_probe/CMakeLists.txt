# Minimal ESP-IDF project: bring up the esp_hosted host over SDIO and ask the
# co-processor what firmware it is running.
#
# SEPARATE FROM AETHER ON PURPOSE. esp_hosted pulls in esp_wifi_remote, which
# REPLACES esp_wifi's implementation -- Aether links the ordinary one today,
# and this question does not justify destabilising a firmware that works.
# LILYGO ship their own coprocessor_download_mode the same way.
cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(hosted_probe)
