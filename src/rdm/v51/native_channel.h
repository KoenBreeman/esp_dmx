#ifndef ESP_DMX_V51_NATIVE_CHANNEL_H
#define ESP_DMX_V51_NATIVE_CHANNEL_H
#ifdef ESP_DMX_V51_CHANNEL
#include "rdm/responder/include/utils.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Install as SET handler only on the unique-owner ESPHome channel definition.
 * Called exclusively by the native responder under lifetime guard and mux;
 * never invoke from application code. SIZE_MAX is explicit unicast DROP. */
size_t rdm_v51_channel_set(dmx_port_t, const rdm_parameter_definition_t *,
                           const rdm_header_t *, const dmx_rx_lease_t *);
#ifdef __cplusplus
}
#endif
#endif
#endif
