# Additional regressions exercise production code with deterministic host mocks.
# No ESP-IDF hardware execution or multicore timing is implied by these tests.
set(RX_RUNTIME_MOCKS ${CMAKE_CURRENT_SOURCE_DIR}/rx_runtime_mocks)
set(RX_RUNTIME_POOL ${CMAKE_CURRENT_SOURCE_DIR}/../src/dmx/rx_pool.c)

function(add_rx_runtime_test name)
    add_executable(${name} ${ARGN})
    target_include_directories(${name} BEFORE PRIVATE ${RX_RUNTIME_MOCKS})
    target_compile_options(${name} PRIVATE -ffunction-sections -fdata-sections)
    set_property(TARGET ${name} APPEND_STRING PROPERTY LINK_FLAGS " -Wl,--gc-sections")
    target_compile_definitions(${name} PRIVATE DMX_RX_POOL_HOST_TEST=1)
    add_test(NAME ${name} COMMAND ${name})
endfunction()

add_rx_runtime_test(rx_receive_runtime_test
    rx_receive_runtime_test.c ../src/dmx/io.c ${RX_RUNTIME_POOL})

foreach(version 5 6)
    add_rx_runtime_test(dmx_timer_runtime_idf${version}_test
        dmx_timer_runtime_test.c ../src/dmx/hal/timer.c)
    target_compile_definitions(dmx_timer_runtime_idf${version}_test PRIVATE
        ESP_IDF_VERSION_MAJOR=${version} IRAM_ATTR=)
endforeach()

add_rx_runtime_test(dmx_auto_timer_test dmx_timer_runtime_test.c ../src/dmx/hal/timer.c)
target_compile_definitions(dmx_auto_timer_test PRIVATE
    ESP_IDF_VERSION_MAJOR=5 IRAM_ATTR= DMX_EXPERIMENTAL_TX_HOST=1)

add_rx_runtime_test(dmx_auto_timer_idf6_test
    dmx_timer_runtime_test.c ../src/dmx/hal/timer.c)
target_compile_definitions(dmx_auto_timer_idf6_test PRIVATE
    ESP_IDF_VERSION_MAJOR=6 IRAM_ATTR= DMX_EXPERIMENTAL_TX_HOST=1)

add_rx_runtime_test(rdm_decoder_runtime_test
    rdm_decoder_runtime_test.c ../src/rdm/driver.c ${RX_RUNTIME_POOL})
# Production codec uses GNU pointer arithmetic and existing signed/unsigned
# loops. Keep other warnings fatal, and provide its ESP-IDF assert dependency.
set_property(TARGET rdm_decoder_runtime_test PROPERTY C_EXTENSIONS ON)
target_compile_definitions(rdm_decoder_runtime_test PRIVATE ESP_IDF_VERSION_MAJOR=5)
target_compile_options(rdm_decoder_runtime_test PRIVATE
    -Wno-error=pedantic -Wno-error=sign-compare -Wno-error=pointer-arith
    "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/assert.h")

# Registration is tested against the real driver and registry; the same
# hardware-header mocks as driver_semaphore_allocation_test are sufficient.
add_executable(rx_callback_runtime_test rx_callback_runtime_test.c ../src/dmx/driver.c)
target_include_directories(rx_callback_runtime_test BEFORE PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../src
    ${CMAKE_CURRENT_SOURCE_DIR}/driver_semaphore_test_mocks)
target_compile_definitions(rx_callback_runtime_test PRIVATE DMX_RX_POOL_HOST_TEST=1)
target_compile_options(rx_callback_runtime_test PRIVATE
    -ffunction-sections -fdata-sections
    -Wno-error=pedantic -Wno-error=unused-parameter -Wno-error=unused-variable
    "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/driver_semaphore_test_mocks/heap_caps.h"
    "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/driver_semaphore_test_mocks/esp_log.h"
    "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/driver_semaphore_test_mocks/esp_intr_alloc.h"
    "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/driver_semaphore_test_mocks/esp_mac.h")
set_property(TARGET rx_callback_runtime_test APPEND_STRING PROPERTY LINK_FLAGS " -Wl,--gc-sections")
add_test(NAME rx_callback_runtime_test COMMAND rx_callback_runtime_test)
