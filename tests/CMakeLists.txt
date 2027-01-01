
cmake_minimum_required(VERSION 3.5)
project(esp_dmx_host_tests C)

find_package(Threads REQUIRED)
find_package(Python3 COMPONENTS Interpreter REQUIRED)

# Compiler and flags
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

add_compile_options(-Wall -Wextra -Werror -pedantic)

# Include directories
include_directories(
    ${CMAKE_SOURCE_DIR}/..
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/../src
    ${CMAKE_SOURCE_DIR}/../src/dmx/include
    ${CMAKE_SOURCE_DIR}/../src/rdm/include
)

set(RX_POOL_SOURCES ../src/dmx/rx_pool.c)

# Helper for tests that use the RX pool
function(add_rx_pool_test target source)
    add_executable(${target} ${source} ${RX_POOL_SOURCES})
    target_compile_definitions(${target} PRIVATE DMX_RX_POOL_HOST_TEST=1)
endfunction()

# RX pool tests
add_rx_pool_test(rx_pool_test rx_pool_test.c)

add_rx_pool_test(driver_lease_concurrency_test
    driver_lease_concurrency_test.c)
target_link_libraries(driver_lease_concurrency_test PRIVATE Threads::Threads)

add_executable(driver_delete_gate_test driver_delete_gate_test.c)
target_link_libraries(driver_delete_gate_test PRIVATE Threads::Threads)

# RX pool overflow tests
add_executable(rx_pool_incarnation_overflow_test
    rx_pool_incarnation_overflow_test.c
    ${RX_POOL_SOURCES})
target_compile_definitions(rx_pool_incarnation_overflow_test PRIVATE
    DMX_RX_POOL_HOST_TEST=1
    DMX_RX_POOL_TEST_FIRST_INCARNATION=18446744073709551614ULL)

add_executable(rx_pool_generation_overflow_test
    rx_pool_generation_overflow_test.c
    ${RX_POOL_SOURCES})
target_compile_definitions(rx_pool_generation_overflow_test PRIVATE
    DMX_RX_POOL_HOST_TEST=1
    DMX_RX_POOL_TEST_FIRST_GENERATION=18446744073709551613ULL)

# UART tests
add_rx_pool_test(uart_break_dmx_variable_length_test
    uart_break_dmx_variable_length_test.c)

add_rx_pool_test(uart_isr_first_bytes_test
    uart_isr_first_bytes_test.c)

add_rx_pool_test(uart_isr_type_refinement_test
    uart_isr_type_refinement_test.c)

# RDM tests using RX pool
add_rx_pool_test(rdm_lease_safety_test
    rdm_lease_safety_test.c)

# RDM driver and responder tests
add_executable(rdm_driver_read_functions_test
    rdm_driver_read_functions_test.c)

add_executable(rdm_driver_read_real_functions_test
    rdm_driver_read_real_functions_test.c)

add_executable(rdm_personality_description_response_test
    rdm_personality_description_response_test.c
    rdm_driver_accessible_stub.c
    ../src/rdm/responder/dmx_setup.c)

target_compile_options(rdm_personality_description_response_test PRIVATE
    -ffunction-sections
    -fdata-sections
)

set_property(TARGET rdm_personality_description_response_test APPEND_STRING
    PROPERTY LINK_FLAGS " -Wl,--gc-sections"
)

# RDM sub-device tests
add_executable(rdm_subdevice_test
    rdm_subdevice_test.c)
target_compile_definitions(rdm_subdevice_test PRIVATE DMX_HOST_TEST=1)

add_executable(rdm_subdevice_integration_test
    rdm_subdevice_integration_test.c)
target_compile_definitions(rdm_subdevice_integration_test PRIVATE
    DMX_HOST_TEST=1)

# DMX I/O offset tests use the production implementation.
add_executable(dmx_io_offset_test
    dmx_io_offset_test.c
    ../src/dmx/io.c
)

target_compile_options(dmx_io_offset_test PRIVATE
    -ffunction-sections
    -fdata-sections
)

set_property(TARGET dmx_io_offset_test APPEND_STRING
    PROPERTY LINK_FLAGS " -Wl,--gc-sections"
)


# Runtime semaphore-allocation fault injection against the production driver.
add_executable(driver_semaphore_allocation_test
    driver_semaphore_allocation_test.c
    ../src/dmx/service.c
    ../src/dmx/driver.c
    ../src/dmx/rx_pool.c
)

target_include_directories(driver_semaphore_allocation_test BEFORE PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
    ${CMAKE_CURRENT_SOURCE_DIR}/driver_semaphore_test_mocks
)

target_compile_definitions(driver_semaphore_allocation_test PRIVATE
    DMX_RX_POOL_HOST_TEST=1
)

target_compile_options(driver_semaphore_allocation_test PRIVATE
    -ffunction-sections
    -fdata-sections
    -Wno-error=pedantic
    -Wno-error=unused-parameter
    -Wno-error=unused-variable
    "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/driver_semaphore_test_mocks/heap_caps.h"
    "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/driver_semaphore_test_mocks/esp_log.h"
    "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/driver_semaphore_test_mocks/esp_intr_alloc.h"
    "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/driver_semaphore_test_mocks/esp_mac.h"

)

set_property(TARGET driver_semaphore_allocation_test APPEND_STRING
    PROPERTY LINK_FLAGS " -Wl,--gc-sections"
)
# Pause real receive before/after the caller copy while a second thread
# exercises disable and the production registry teardown gate.
add_executable(rx_into_lifecycle_test rx_into_lifecycle_test.c
    ../src/dmx/io.c ../src/dmx/service.c ../src/dmx/driver.c ../src/dmx/rx_pool.c)
foreach(prop INCLUDE_DIRECTORIES COMPILE_DEFINITIONS COMPILE_OPTIONS)
    get_target_property(rx_prop driver_semaphore_allocation_test ${prop})
    set_property(TARGET rx_into_lifecycle_test PROPERTY ${prop} "${rx_prop}")
endforeach()
target_compile_definitions(rx_into_lifecycle_test PRIVATE _POSIX_C_SOURCE=200809L)
target_compile_options(rx_into_lifecycle_test PRIVATE -fno-builtin-memcpy)
target_link_libraries(rx_into_lifecycle_test PRIVATE Threads::Threads)
set_property(TARGET rx_into_lifecycle_test APPEND_STRING PROPERTY LINK_FLAGS
    " -Wl,--gc-sections,--wrap=memcpy,--wrap=xSemaphoreTake,--wrap=dmx_driver_lease_released")
# Register all tests
enable_testing()
add_executable(v51_identify_operations v51_identify_operations.c
    ../src/rdm/v51/identify_operation.c)
add_test(NAME v51_identify_operations COMMAND v51_identify_operations)
add_test(NAME rx_into_lifecycle_test COMMAND rx_into_lifecycle_test)

add_test(
    NAME driver_rdm_source_regression_test
    COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/driver_rdm_source_regression_test.py
)
add_test(NAME rx_pool_test
    COMMAND rx_pool_test)
add_test(NAME driver_lease_concurrency_test
    COMMAND driver_lease_concurrency_test)
add_test(NAME driver_delete_gate_test
    COMMAND driver_delete_gate_test)

add_test(NAME rx_pool_incarnation_overflow_test
    COMMAND rx_pool_incarnation_overflow_test)
add_test(NAME rx_pool_generation_overflow_test
    COMMAND rx_pool_generation_overflow_test)

add_test(NAME uart_break_dmx_variable_length_test
    COMMAND uart_break_dmx_variable_length_test)
add_test(NAME uart_isr_first_bytes_test
    COMMAND uart_isr_first_bytes_test)
add_test(NAME uart_isr_type_refinement_test
    COMMAND uart_isr_type_refinement_test)

add_test(NAME rdm_lease_safety_test
    COMMAND rdm_lease_safety_test)
add_test(NAME rdm_driver_read_functions_test
    COMMAND rdm_driver_read_functions_test)
add_test(NAME rdm_driver_read_real_functions_test
    COMMAND rdm_driver_read_real_functions_test)
add_test(NAME rdm_personality_description_response_test
    COMMAND rdm_personality_description_response_test)
add_test(NAME rdm_subdevice_test
    COMMAND rdm_subdevice_test)
add_test(NAME rdm_subdevice_integration_test
    COMMAND rdm_subdevice_integration_test)
add_test(NAME dmx_io_offset_test
    COMMAND dmx_io_offset_test)

find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_test(NAME rdm_responder_lease_source_test
    COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/rdm_responder_lease_source_test.py)

add_test(NAME driver_semaphore_allocation_source_test
    COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/driver_semaphore_allocation_source_test.py)
add_test(NAME driver_semaphore_allocation_test
    COMMAND driver_semaphore_allocation_test)

include("${CMAKE_CURRENT_SOURCE_DIR}/rx_runtime_tests.cmake")

add_executable(v53_snapshot v53_snapshot.c ../src/rdm/v53/rdm_v53_transfer.c)
target_include_directories(v53_snapshot PRIVATE ../src/rdm/v53)
add_test(NAME v53_snapshot COMMAND v53_snapshot)

add_executable(v54_route v54_route.c ../src/rdm/v54/rdm_v54_inventory.c)
target_include_directories(v54_route PRIVATE ../src/rdm/v54)
add_test(NAME v54_route COMMAND v54_route)
