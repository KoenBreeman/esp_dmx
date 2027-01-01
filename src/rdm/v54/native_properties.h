#ifndef ESP_DMX_V54_NATIVE_PROPERTIES_H
#define ESP_DMX_V54_NATIVE_PROPERTIES_H
#ifdef ESP_DMX_V54_NATIVE_PROPERTIES
#include "dmx/include/types.h"
#include "rdm/include/types.h"
#include "rdm_v54_properties.h"
struct dmx_driver_t;
#ifdef __cplusplus
extern "C" {
#endif
/* Register before bus service. Root endpoint PIDs only. All selected GET/SET
 * pairs and timing-description dependency are registered atomically.
 * The product owns state, physical/virtual endpoint applicability, policy,
 * scheduling and any persistence. No blocking, allocation, driver reentry or
 * slow hardware/network/flash callbacks in the responder task.
 * read writes at most cap bytes and returns the complete response PD.
 * apply must be atomic, including Endpoint ALL; on a NACK no mutation occurred.
 * Discovery commands commit accepted owner scheduling, not discovery results.
 * An ACK is encoded before apply; a lost TX after success is ambiguous.
 * No automatic retries. Owner must remain alive while registered. */
typedef struct {
  void *ctx;
  uint16_t mask;
  uint16_t (*read)(void *,uint16_t,const uint8_t *,size_t,uint8_t *,size_t,size_t *);
  uint16_t (*apply)(void *,uint16_t,const uint8_t *,size_t);
} v54_property_ops_t;
bool rdm_v54_register_properties(dmx_port_t,const v54_property_ops_t *);
bool rdm_v54_property_enabled_locked(struct dmx_driver_t *,rdm_pid_t);
#ifdef __cplusplus
}
#endif
#endif
#endif
