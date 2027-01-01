#pragma once
#ifdef ESP_DMX_V51_DIAGNOSTICS
#include "rdm/responder/include/utils.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Explicit opt-in; before bus service. Root or actual sub-device 1..512.
 * Unit number uses a successful NVS read, otherwise initial. Re-registration
 * preserves the current value. It never promises rig-wide uniqueness. */
/* Physical RDM error observer owns counting/filtering and atomic reset.
 * Snapshot is coherent; each count saturates at UINT16_MAX; ignore DUB
 * response periods, distinguish targeted/broadcast packet errors. Borrowed
 * ctx lives for the port lifetime. No wait/reentry/allocation in callbacks. */
typedef struct {
  uint16_t short_message,length_mismatch,checksum_fail;
} v51_comms_status_t;
typedef struct {
  void *ctx;
  bool (*snapshot)(void *,v51_comms_status_t *);
  bool (*reset)(void *);
} v51_comms_ops_t;
bool rdm_v51_register_comms_status(dmx_port_t,const v51_comms_ops_t *);
bool rdm_v51_register_uart_comms(dmx_port_t port);
bool rdm_v51_register_test_data(dmx_port_t,rdm_sub_device_t);
bool rdm_v51_register_unit_number(dmx_port_t,rdm_sub_device_t,uint32_t initial);
bool rdm_v51_test_data_all_enabled_locked(dmx_driver_t *);
size_t rdm_v51_test_data_all_locked(dmx_port_t,dmx_driver_t *,const rdm_header_t *,
                                    const dmx_rx_lease_t *,bool answerless);
#ifdef __cplusplus
}
#endif
#endif
