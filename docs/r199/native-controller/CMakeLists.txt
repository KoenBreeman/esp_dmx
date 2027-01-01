cmake_minimum_required(VERSION 3.16)

if(NOT IS_DIRECTORY "${R199_ARCHIVED_LIBRARY}/examples/ESPIDF_RDMController")
  message(FATAL_ERROR "Set R199_ARCHIVED_LIBRARY to the verified controller ZIP's esp_dmx directory")
endif()
set(EXTRA_COMPONENT_DIRS "${R199_ARCHIVED_LIBRARY}")
include("${R199_ARCHIVED_LIBRARY}/examples/r197-98/profiles.cmake")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(r199_native_controller_example)
