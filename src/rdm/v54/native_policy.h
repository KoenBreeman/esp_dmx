#ifndef RDM_V54_NATIVE_POLICY_H
#define RDM_V54_NATIVE_POLICY_H
#ifdef ESP_DMX_V54_NATIVE_POLICY
#include "rdm/responder/include/utils.h"
#include "rdm_v54_properties.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Actual downstream scheduler owner, not a local responder queue policy.
 * All callbacks are bounded task-context snapshots/CAS; no bus traffic,
 * allocation, driver reentry or durable storage here. read returns the
 * actual committed setting, count (4..255), and global revision. apply
 * commits atomically against expected revision; false changes nothing.
 * ALL excludes root and requires every existing SD to share this backend.
 * Standard settings map to STATUS_NONE/ADVISORY/WARNING/ERROR, never LAST.
 * Custom settings require describe; owner defines their scheduling behavior.
 * Register both PIDs before starting service; borrowed ctx outlives entry. */
typedef struct {
  void *ctx;
  bool (*read)(void *,uint16_t,uint8_t *,uint8_t *,uint64_t *);
  bool (*apply)(void *,uint16_t,uint8_t,uint64_t);
  bool (*describe)(void *,uint16_t,uint8_t,uint8_t *,size_t,size_t *);
  bool all;
} v54_policy_ops_t;
bool rdm_v54_register_policy(dmx_port_t,rdm_sub_device_t,const v54_policy_ops_t *);
bool rdm_v54_policy_enabled_locked(dmx_driver_t *,rdm_sub_device_t,rdm_pid_t);
bool rdm_v54_policy_all_enabled_locked(dmx_driver_t *,rdm_pid_t);
size_t rdm_v54_policy_all_locked(dmx_port_t,dmx_driver_t *,const rdm_header_t *,
                                 const dmx_rx_lease_t *,bool);
#ifdef __cplusplus
}
#endif
#endif
#endif
