#pragma once
#ifdef ESP_DMX_V51_NSC
#include "dmx/include/types.h"
#include "rdm_v51_providers.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Provider must observe the physical NSC stream before frame loss/filtering.
 * Snapshot is coherent; reset is immediate and linearizable against observation.
 * Neither callback may allocate, wait, reenter the DMX driver or invent fields.
 * Context is borrowed for the port lifetime. No registration from RX leases. */
typedef struct {
  void *ctx;
  uint8_t supported;
  bool (*snapshot)(void *,v51_nsc_t *);
  bool (*reset)(void *);
} v51_native_nsc_ops_t;
bool rdm_v51_register_nsc(dmx_port_t,const v51_native_nsc_ops_t *);
#ifdef __cplusplus
}
#endif
#endif
