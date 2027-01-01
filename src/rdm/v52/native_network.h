#pragma once
#ifdef ESP_DMX_V52_NETWORK
#include "rdm/responder/include/product_info.h"
#include "rdm_v52_owner.h"
#ifdef __cplusplus
extern "C" {
#endif
#define V52_GET_MASK UINT16_C(0x3c7f)
/* Root-only product adapter. Acquire is nonblocking; returned snapshot and
 * referenced memory stay immutable until release. No network calls/driver
 * reentry from callbacks. Explicit fixed mask before starting bus service. */
typedef struct {
  void *ctx;
  bool (*acquire)(void *,v52_snapshot_t *);
  void (*release)(void *);
  uint16_t get_mask;
#ifdef ESP_DMX_V52_NETWORK_SET
  /* Optional separate mutation context; reserve/arm/abort are bounded and
   * nonblocking in responder task. Arm cannot fail. Caller confirms TX once
   * after dispatch before invoking actual network owner in application task. */
  void *set_ctx;
  uint16_t set_mask;
  uint32_t delay_ms;
  bool (*reserve)(void *,uint16_t,const uint8_t *,size_t);
  void (*arm)(void *,uint64_t);
  void (*abort)(void *);
#endif
} v52_network_ops_t;
bool rdm_v52_register_network(dmx_port_t port,const v52_network_ops_t *ops);
/* Remove the exact registered provider in application context. Caller stops
 * and accounts for its mutation work first; waiting network responses prevent
 * removal. Completed responses own their bytes and remain available. On
 * success no driver callbacks refer to these contexts; unrelated PIDs stay. */
bool rdm_v52_unregister_network(dmx_port_t port,const v52_network_ops_t *ops);
#ifdef __cplusplus
}
#endif
#endif
