# Opt-in; no duplicate source compilation when SENSOR_SUBSCRIBE is enabled.
option(ESP_DMX_ENABLE_V51_PACKED "Experimental v5.1 native packed RDM" OFF)
if(ESP_DMX_ENABLE_V51_PACKED)
  target_compile_definitions(${COMPONENT_LIB} PUBLIC ESP_DMX_V51_PACKED=1)
  if(NOT ESP_DMX_ENABLE_V51_SENSOR_SUBSCRIBE)
    target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_LIST_DIR}")
    target_sources(${COMPONENT_LIB} PRIVATE
      "${CMAKE_CURRENT_LIST_DIR}/rdm_v51_wire.c"
      "${CMAKE_CURRENT_LIST_DIR}/rdm_v51_shapes.c"
      "${CMAKE_CURRENT_LIST_DIR}/rdm_v51_responder.c")
  endif()
endif()
