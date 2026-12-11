cmake_minimum_required(VERSION 3.5)
project(esp_dmx_host_tests C)
find_package(Threads REQUIRED)

# Compiler and flags
set(CMAKE_C_STANDARD 99)
set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Wall -Wextra -pedantic")

# Include directories
include_directories(${CMAKE_SOURCE_DIR}/..)
include_directories(${CMAKE_SOURCE_DIR})
include_directories(${CMAKE_SOURCE_DIR}/../src)
include_directories(${CMAKE_SOURCE_DIR}/../src/dmx/include)
include_directories(${CMAKE_SOURCE_DIR}/../src/rdm/include)

# Source files for RX pool tests
set(RX_POOL_SOURCES
    ../src/dmx/rx_pool.c
)

# Test executables
add_executable(rx_pool_test 
    rx_pool_test.c 
    ${RX_POOL_SOURCES})

add_executable(driver_lease_concurrency_test
    driver_lease_concurrency_test.c
    ${RX_POOL_SOURCES})
target_link_libraries(driver_lease_concurrency_test PRIVATE Threads::Threads)
target_compile_definitions(driver_lease_concurrency_test PRIVATE
    DMX_RX_POOL_HOST_TEST=1)

add_executable(driver_delete_gate_test driver_delete_gate_test.c)
target_link_libraries(driver_delete_gate_test PRIVATE Threads::Threads)

add_executable(uart_break_dmx_variable_length_test 
    uart_break_dmx_variable_length_test.c 
    ${RX_POOL_SOURCES})

add_executable(uart_isr_first_bytes_test 
    uart_isr_first_bytes_test.c 
    ${RX_POOL_SOURCES})

add_executable(rdm_lease_safety_test 
    rdm_lease_safety_test.c 
    ${RX_POOL_SOURCES})

add_executable(rdm_driver_read_functions_test 
    rdm_driver_read_functions_test.c)

add_executable(rdm_driver_read_real_functions_test 
    rdm_driver_read_real_functions_test.c)

add_executable(rdm_responder_explicit_lease_test 
    rdm_responder_explicit_lease_test.c)

# Add all tests
enable_testing()
add_test(NAME rx_pool_test COMMAND rx_pool_test)
add_test(NAME driver_lease_concurrency_test COMMAND driver_lease_concurrency_test)
add_test(NAME driver_delete_gate_test COMMAND driver_delete_gate_test)
add_test(NAME uart_break_dmx_variable_length_test COMMAND uart_break_dmx_variable_length_test)
add_test(NAME uart_isr_first_bytes_test COMMAND uart_isr_first_bytes_test)
add_test(NAME rdm_lease_safety_test COMMAND rdm_lease_safety_test)
add_test(NAME rdm_driver_read_functions_test COMMAND rdm_driver_read_functions_test)
add_test(NAME rdm_driver_read_real_functions_test COMMAND rdm_driver_read_real_functions_test)
add_test(NAME rdm_responder_explicit_lease_test COMMAND rdm_responder_explicit_lease_test)
