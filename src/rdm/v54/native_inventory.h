#ifndef ESP_DMX_V54_NATIVE_INVENTORY_H
#define ESP_DMX_V54_NATIVE_INVENTORY_H
#ifdef ESP_DMX_V54_NATIVE_INVENTORY
#include "dmx/include/types.h"
#include "rdm/include/types.h"
#include "rdm_v54_inventory.h"
struct dmx_driver_t;
#ifdef __cplusplus
extern "C" {
#endif
typedef enum {V54_SOURCE_OK, V54_SOURCE_BUSY, V54_SOURCE_UNKNOWN} v54_source_t;
/* Explicit product owner, before bus service. Root only, four GET PIDs.
 * acquire returns a prevalidated immutable view, with a nonzero generation
 * never reused for different content within the owner lifetime. Same generation
 * implies identical count, entries and change number. No allocation, network,
 * driver reentry or blocking in either callback. Only OK owns a lease.
 * Release after bounded page copy; never retain owner memory across TX.
 * timeout_us is product policy, not a normative wire timing constant.
 * Keep ctx alive while registered; registration is immutable. */
typedef struct {
  void *ctx;
  v54_source_t (*acquire)(void *,v54_view_kind_t,uint16_t,v54_view_t *);
  void (*release)(void *);
  uint64_t timeout_us;
} v54_inventory_ops_t;
bool rdm_v54_register_inventory(dmx_port_t,const v54_inventory_ops_t *);
/* Publish one owner-observed change, in application task context only.
 * On false the owner retains the event and retries outside the RX path.
 * On true the existing queue owns the bytes through TX_DONE/LAST. This
 * function neither changes counters nor schedules discovery. */
bool rdm_v54_publish_inventory_change(dmx_port_t,const v54_view_t *,uint8_t priority);
bool rdm_v54_inventory_enabled_locked(struct dmx_driver_t *,rdm_pid_t);
#ifdef __cplusplus
}
#endif
#endif
#endif
