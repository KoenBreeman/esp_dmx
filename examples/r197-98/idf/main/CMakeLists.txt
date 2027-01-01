get_filename_component(dmx_component "${ESP_DMX_SOURCE}" NAME)
idf_component_register(SRCS "standard_responder.c" REQUIRES "${dmx_component}")
