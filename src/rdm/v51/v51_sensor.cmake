# Included AFTER the existing idf_component_register. Default is OFF.
# No target sources, definitions, or include directories are added when OFF.
option(ESP_DMX_ENABLE_V51_SENSOR_SUBSCRIBE "Experimental v5.1 RDM sensor subscription" OFF)
if(ESP_DMX_ENABLE_V51_SENSOR_SUBSCRIBE)
  target_compile_definitions(${COMPONENT_LIB} PUBLIC ESP_DMX_V51_SENSOR_SUBSCRIBE=1)
  target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_LIST_DIR}")
  target_sources(${COMPONENT_LIB} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/rdm_v51_wire.c"
    "${CMAKE_CURRENT_LIST_DIR}/rdm_v51_shapes.c"
    "${CMAKE_CURRENT_LIST_DIR}/rdm_v51_responder.c"
    "${CMAKE_CURRENT_LIST_DIR}/rdm_v51_providers.c")
endif()
