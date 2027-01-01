get_filename_component(dmx_component "${R199_ARCHIVED_LIBRARY}" NAME)
idf_component_register(
  SRCS "${R199_ARCHIVED_LIBRARY}/examples/ESPIDF_RDMController/ESPIDF_RDMController.c"
  REQUIRES "${dmx_component}"
)
