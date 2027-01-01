# ESP-DMX requires ESP-IDF 5.4.3 or newer (including 6.x).
# IDF 4.x support has been removed in v5.0.0 / Fix21J.
if(NOT DEFINED IDF_VERSION_MAJOR)
  message(FATAL_ERROR "ESP-DMX: IDF_VERSION_MAJOR is not defined; ESP-IDF is required.")
endif()
# Require ESP-IDF >= 5.4.3 (patch level inclusive).
if(IDF_VERSION_MAJOR LESS 5)
  message(FATAL_ERROR "ESP-DMX requires ESP-IDF 5.4.3 or newer (found ${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}.${IDF_VERSION_PATCH})")
elseif(IDF_VERSION_MAJOR EQUAL 5 AND IDF_VERSION_MINOR LESS 4)
  message(FATAL_ERROR "ESP-DMX requires ESP-IDF 5.4.3 or newer (found ${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}.${IDF_VERSION_PATCH})")
elseif(IDF_VERSION_MAJOR EQUAL 5 AND IDF_VERSION_MINOR EQUAL 4 AND IDF_VERSION_PATCH LESS 3)
  message(FATAL_ERROR "ESP-DMX requires ESP-IDF 5.4.3 or newer (found ${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}.${IDF_VERSION_PATCH})")
endif()

set(ESP_DMX_REQUIRES
  esp_timer
  esp_common
  esp_hw_support
  nvs_flash
  esp_driver_gptimer
)

if("${IDF_VERSION_MAJOR}" GREATER_EQUAL 6)
  # IDF 6: uart/gpio are separate components
  list(APPEND ESP_DMX_REQUIRES
    esp_driver_uart
    esp_hal_uart
    esp_driver_gpio
  )
else()
  # IDF 5.4/5.5: many UART/GPIO symbols still provided via the driver component
  list(APPEND ESP_DMX_REQUIRES driver)
endif()

idf_component_register(
  SRCS
       # DMX driver HAL
       "src/dmx/hal/uart.c"
       "src/dmx/hal/timer.c"
       "src/dmx/hal/nvs.c"
       "src/dmx/hal/gpio.c"

       # DMX driver and sniffer
       "src/dmx/service.c"
       "src/dmx/driver.c"
       "src/dmx/io.c"
       "src/dmx/device.c"
       "src/dmx/parameter.c"
       "src/dmx/sniffer.c"
       "src/dmx/rx_pool.c"

       # RDM driver
       "src/rdm/driver.c"

       # RDM controller
       "src/rdm/controller/discovery.c"
       "src/rdm/controller/product_info.c"
       "src/rdm/controller/device_control.c"
       "src/rdm/controller/dmx_setup.c"
       "src/rdm/controller/utils.c"
       "src/rdm/controller/queue.c"

       # RDM responder
       "src/rdm/responder.c"
       "src/rdm/responder/discovery.c"
       "src/rdm/responder/product_info.c"
       "src/rdm/responder/rdm_info.c"
       "src/rdm/responder/device_control.c"
       "src/rdm/responder/queue_status.c"
       "src/rdm/responder/dmx_setup.c"
       "src/rdm/responder/sensor_parameter.c"
       "src/rdm/responder/power_lamp.c"
       "src/rdm/responder/utils.c"
       "src/rdm/responder/subdevice.c"
  INCLUDE_DIRS "src"
  REQUIRES ${ESP_DMX_REQUIRES}
)

# Optional, default-OFF v5.1 sensor subscription. Existing target is unchanged when OFF.
include("${CMAKE_CURRENT_LIST_DIR}/src/rdm/v51/v51_sensor.cmake")

include("${CMAKE_CURRENT_LIST_DIR}/src/rdm/v51/v51_status.cmake")

include("${CMAKE_CURRENT_LIST_DIR}/src/rdm/v51/v51_pml.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/src/rdm/v51/v51_packed.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/src/rdm/v51/v51_session.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/src/rdm/v51/v51_tags.cmake")

option(ESP_DMX_ENABLE_V51_CHANNEL "Experimental v5.1 owned channel setter" OFF)
if(ESP_DMX_ENABLE_V51_CHANNEL)
  target_compile_definitions(${COMPONENT_LIB} PUBLIC ESP_DMX_V51_CHANNEL=1)
endif()

option(ESP_DMX_ENABLE_V51_DIAGNOSTICS "Experimental RDM diagnostics and unit-number providers" OFF)
if(ESP_DMX_ENABLE_V51_DIAGNOSTICS)
  target_compile_definitions(${COMPONENT_LIB} PUBLIC ESP_DMX_V51_DIAGNOSTICS=1)
endif()

option(ESP_DMX_ENABLE_V51_METADATA "Experimental product and slot metadata providers" OFF)
if(ESP_DMX_ENABLE_V51_METADATA)
  if(NOT ESP_DMX_ENABLE_V51_SESSION)
    message(FATAL_ERROR "V51_METADATA requires V51_SESSION")
  endif()
  target_compile_definitions(${COMPONENT_LIB} PUBLIC ESP_DMX_V51_METADATA=1)
endif()

option(ESP_DMX_ENABLE_V51_CONTROLS "Experimental transactional factory/block/identify owners" OFF)
if(ESP_DMX_ENABLE_V51_CONTROLS)
  if(NOT ESP_DMX_ENABLE_V51_SESSION)
    message(FATAL_ERROR "V51_CONTROLS requires V51_SESSION")
  endif()
  target_compile_definitions(${COMPONENT_LIB} PUBLIC ESP_DMX_V51_CONTROLS=1)
  target_sources(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/src/rdm/v51/rdm_v51_controls.c")
  target_sources(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/src/rdm/v51/identify_operation.c")
  if(NOT ESP_DMX_ENABLE_V51_DESCRIPTIONS)
    target_sources(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/src/rdm/v51/rdm_v51_optional.c")
  endif()
endif()

option(ESP_DMX_ENABLE_V52_NETWORK "Experimental read-only IPv4 owner" OFF)
if(ESP_DMX_ENABLE_V52_NETWORK)
  if(NOT ESP_DMX_ENABLE_V51_SESSION)
    message(FATAL_ERROR "V52_NETWORK requires V51_SESSION")
  endif()
  target_compile_definitions(${COMPONENT_LIB} PUBLIC ESP_DMX_V52_NETWORK=1)
  target_sources(${COMPONENT_LIB} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/src/rdm/v52/rdm_v52_ipv4.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/rdm/v52/rdm_v52_owner.c")
endif()

option(ESP_DMX_ENABLE_V52_FIXTURE "Experimental atomic fixture metadata" OFF)
if(ESP_DMX_ENABLE_V52_FIXTURE)
  if(NOT ESP_DMX_ENABLE_V51_METADATA)
    message(FATAL_ERROR "V52_FIXTURE requires V51_METADATA")
  endif()
  target_compile_definitions(${COMPONENT_LIB} PUBLIC ESP_DMX_V52_FIXTURE=1)
endif()

option(ESP_DMX_ENABLE_V52_NETWORK_SET "Experimental owner-verified IPv4 SET responder" OFF)
if(ESP_DMX_ENABLE_V52_NETWORK_SET)
  if(NOT ESP_DMX_ENABLE_V52_NETWORK)
    message(FATAL_ERROR "V52_NETWORK_SET requires V52_NETWORK")
  endif()
  target_compile_definitions(${COMPONENT_LIB} PUBLIC ESP_DMX_V52_NETWORK_SET=1)
  target_sources(${COMPONENT_LIB} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/src/rdm/v52/rdm_v52_apply.c")
endif()

# Offline owner/codec building blocks only; no automatic PID advertisement.
option(ESP_DMX_ENABLE_V53_TRANSFER_CORE "Experimental owner-side transfer core" OFF)
if(ESP_DMX_ENABLE_V53_TRANSFER_CORE)
  target_sources(${COMPONENT_LIB} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/src/rdm/v53/rdm_v53_transfer.c")
endif()

option(ESP_DMX_ENABLE_V54_INVENTORY_CORE "Experimental endpoint-inventory codec" OFF)
if(ESP_DMX_ENABLE_V54_INVENTORY_CORE)
  target_sources(${COMPONENT_LIB} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/src/rdm/v54/rdm_v54_inventory.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/rdm/v54/rdm_v54_continuation.c"
    "${CMAKE_CURRENT_LIST_DIR}/src/rdm/v51/rdm_v51_continuation.c")
endif()

option(ESP_DMX_ENABLE_V54_NATIVE_INVENTORY "Experimental root inventory provider" OFF)
if(ESP_DMX_ENABLE_V54_NATIVE_INVENTORY)
  if(NOT ESP_DMX_ENABLE_V54_INVENTORY_CORE)
    message(FATAL_ERROR "V54_NATIVE_INVENTORY requires V54_INVENTORY_CORE")
  endif()
  target_compile_definitions(${COMPONENT_LIB} PUBLIC ESP_DMX_V54_NATIVE_INVENTORY=1)
endif()

option(ESP_DMX_ENABLE_V54_PROPERTIES "Experimental gateway property codecs and owner providers" OFF)
if(ESP_DMX_ENABLE_V54_PROPERTIES)
  if(NOT ESP_DMX_ENABLE_V54_INVENTORY_CORE OR NOT ESP_DMX_ENABLE_V51_SESSION)
    message(FATAL_ERROR "V54_PROPERTIES requires V54_INVENTORY_CORE and V51_SESSION")
  endif()
  target_compile_definitions(${COMPONENT_LIB} PUBLIC ESP_DMX_V54_PROPERTIES=1)
  target_sources(${COMPONENT_LIB} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/src/rdm/v54/rdm_v54_properties.c")
endif()

option(ESP_DMX_ENABLE_V54_NATIVE_PROPERTIES "Experimental root gateway property provider" OFF)
if(ESP_DMX_ENABLE_V54_NATIVE_PROPERTIES)
  if(NOT ESP_DMX_ENABLE_V54_PROPERTIES OR NOT ESP_DMX_ENABLE_V54_NATIVE_INVENTORY)
    message(FATAL_ERROR "V54_NATIVE_PROPERTIES requires V54_PROPERTIES and V54_NATIVE_INVENTORY")
  endif()
  target_compile_definitions(${COMPONENT_LIB} PUBLIC ESP_DMX_V54_NATIVE_PROPERTIES=1)
endif()

option(ESP_DMX_ENABLE_V54_CONTROLLER_INVENTORY "Experimental gateway controller inventory" OFF)
if(ESP_DMX_ENABLE_V54_CONTROLLER_INVENTORY)
  if(NOT ESP_DMX_ENABLE_V54_INVENTORY_CORE OR NOT ESP_DMX_ENABLE_V51_SESSION)
    message(FATAL_ERROR "V54_CONTROLLER_INVENTORY requires V54_INVENTORY_CORE and V51_SESSION")
  endif()
  target_compile_definitions(${COMPONENT_LIB} PUBLIC ESP_DMX_V54_CONTROLLER_INVENTORY=1)
  target_sources(${COMPONENT_LIB} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/src/rdm/v54/rdm_v54_controller.c")
endif()

option(ESP_DMX_ENABLE_V54_NATIVE_POLICY "Experimental native downstream status policy owner" OFF)
if(ESP_DMX_ENABLE_V54_NATIVE_POLICY)
  if(NOT ESP_DMX_ENABLE_V54_PROPERTIES)
    message(FATAL_ERROR "V54_NATIVE_POLICY requires V54_PROPERTIES")
  endif()
  target_compile_definitions(${COMPONENT_LIB} PUBLIC ESP_DMX_V54_NATIVE_POLICY=1)
endif()
