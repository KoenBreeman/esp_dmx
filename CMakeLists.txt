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
  LDFRAGMENTS "h57_freertos_candidate.lf"
  INCLUDE_DIRS "src"
  REQUIRES ${ESP_DMX_REQUIRES}
)
