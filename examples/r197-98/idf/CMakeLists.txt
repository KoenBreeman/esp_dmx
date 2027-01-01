cmake_minimum_required(VERSION 3.16)

get_filename_component(ESP_DMX_SOURCE "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(EXTRA_COMPONENT_DIRS "${ESP_DMX_SOURCE}")
include("${ESP_DMX_SOURCE}/examples/r197-98/profiles.cmake")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(r198_bench)
