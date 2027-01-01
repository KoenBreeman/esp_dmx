cmake_minimum_required(VERSION 3.16)
project(esp_dmx_release_isolation C)

# Use production selection; the native ISR/dispatch tests cover hardware-facing objects.
set(IDF_VERSION_MAJOR 5)
set(IDF_VERSION_MINOR 4)
set(IDF_VERSION_PATCH 3)
function(idf_component_register)
  file(WRITE "${CMAKE_BINARY_DIR}/anchor.c" "typedef int host_archive_anchor;\n")
  add_library(probe STATIC "${CMAKE_BINARY_DIR}/anchor.c")
  set(COMPONENT_LIB probe PARENT_SCOPE)
endfunction()
get_filename_component(LIB "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
include("${LIB}/CMakeLists.txt")
get_target_property(selected probe SOURCES)
get_target_property(defs probe COMPILE_DEFINITIONS)
get_target_property(interface_defs probe INTERFACE_COMPILE_DEFINITIONS)
file(WRITE "${CMAKE_BINARY_DIR}/selection.txt" "${selected}\n${defs}\n${interface_defs}\n")

target_include_directories(probe PUBLIC "${LIB}/src")
target_compile_options(probe PRIVATE -O1 -g -fsanitize=address,undefined
  -fno-sanitize-recover=all -ffunction-sections -fdata-sections -fno-pie)
add_executable(isolation_probe probe.c)
target_compile_options(isolation_probe PRIVATE -g -fsanitize=address,undefined -fno-pie)
target_link_options(isolation_probe PRIVATE -fsanitize=address,undefined -no-pie -Wl,--gc-sections)
target_link_libraries(isolation_probe PRIVATE probe)

if(ESP_DMX_ENABLE_V52_NETWORK_SET AND ESP_DMX_ENABLE_V53_TRANSFER_CORE AND
   ESP_DMX_ENABLE_V54_CONTROLLER_INVENTORY AND ESP_DMX_ENABLE_V51_OWNER)
  add_executable(standalone_contracts "${LIB}/tests/r18385_contracts.c")
  target_compile_options(standalone_contracts PRIVATE -g -fsanitize=address,undefined
    -fno-sanitize-recover=all -fno-pie)
  target_link_options(standalone_contracts PRIVATE -fsanitize=address,undefined -no-pie -Wl,--gc-sections)
  target_link_libraries(standalone_contracts PRIVATE probe)
endif()

add_library(isolation_native OBJECT
  "${LIB}/src/rdm/responder.c" "${LIB}/src/rdm/responder/utils.c"
  "${LIB}/src/rdm/responder/product_info.c")
target_link_libraries(isolation_native PRIVATE probe)
target_compile_definitions(isolation_native PRIVATE DMX_RX_POOL_HOST_TEST=1 ESP_IDF_VERSION_MAJOR=5)
target_compile_options(isolation_native PRIVATE -O1 -g -ffunction-sections -fdata-sections
  "SHELL:-include \"${LIB}/tests/assert.h\""
  "SHELL:-include \"${LIB}/tests/isr_regression/mocks/host_compat.h\"")
target_include_directories(isolation_native PRIVATE
  "${LIB}/tests/isr_regression/mocks" "${LIB}/tests/rx_runtime_mocks" "${LIB}/tests"
  "${LIB}/src/dmx/include" "${LIB}/src/rdm/include")

# Archive the portable release sources and keep native_controller.c in the selection
# report only: it uses the target transport, exercised by separate native fixtures.
list(FILTER selected EXCLUDE REGEX "/native_controller[.]c$")
set_property(TARGET probe PROPERTY SOURCES "${selected}")
