# Independent of sensor subscription, after idf_component_register.
option(ESP_DMX_ENABLE_V51_STATUS "Experimental v5.1 RDM status" OFF)
if(ESP_DMX_ENABLE_V51_STATUS)
  target_compile_definitions(${COMPONENT_LIB} PUBLIC ESP_DMX_V51_STATUS=1)
  target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_LIST_DIR}")
  target_sources(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/rdm_v51_status.c")
endif()
