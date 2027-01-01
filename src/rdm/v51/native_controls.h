#pragma once
#ifdef ESP_DMX_V51_CONTROLS
#include "rdm/responder/include/utils.h"
#include "identify_binding.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Typed actual owner, copied descriptor/borrowed context. read is coherent
 * and side-effect free. apply is a compare-and-commit operation: false means
 * no selected owner state changed, true means all selected state is committed.
 * Owner stages persistence and sync with the real application; no flash I/O,
 * waits, allocations or driver reentry here. ALL capability requires every
 * real SD registered with the exact same backend and global revision. Root
 * must not be changed by an ALL apply. */
typedef struct {
  void *ctx;
  bool (*read)(void *,uint16_t sd,uint16_t *value,uint64_t *revision);
  bool (*apply)(void *,uint16_t sd,uint16_t value,uint64_t expected);
  bool all;
} v51_control_ops_t;

bool rdm_v51_register_factory_defaults(dmx_port_t,rdm_sub_device_t,const v51_control_ops_t *);
bool rdm_v51_register_identify_timeout(dmx_port_t,rdm_sub_device_t,const v51_control_ops_t *);

/* Actual address owner: each member corresponds to an existing SD and its
 * real footprint. Apply uses v51_block_plan with owner-owned state, CAS and
 * all-or-nothing publication. Do not write root or create a second registry. */
typedef struct {
  void *ctx;
  bool (*snapshot)(void *,const v51_block_member_t **,size_t *,uint64_t *);
  bool (*apply)(void *,uint16_t base,uint64_t expected);
} v51_block_ops_t;
bool rdm_v51_register_block_address(dmx_port_t,const v51_block_ops_t *);

/* Concrete backend for existing native DMX_START_ADDRESS entries only.
 * Supply one scratch member per real SD (max 512), no second registry.
 * All owner fields are stable for the port lifetime except internal epochs.
 * Reject any custom callback, custom address handler or missing footprint. */
typedef struct {
  dmx_port_t port;
  v51_block_member_t *members;
  size_t capacity;
  uint64_t registration_epoch;
} v51_native_block_owner_t;
bool rdm_v51_register_native_block_address(v51_native_block_owner_t *);
/* Internal existing native address source; caller owns mux. */
dmx_parameter_t *rdm_v51_native_block_entry_locked(dmx_port_t,rdm_sub_device_t,
                                                 uint16_t *footprint,uint16_t *address);

/* Serialized owner retry only for a confirmed OFF. Keep the port and timer
 * alive and bound to the same sub-device until the pending event is queued. */
bool rdm_v51_identify_retry_off(dmx_port_t, uint16_t sd, v51_identify_t *timer);

/* Native queue adapter for P16 owner bank. Call from existing serialized
 * task after timeout SET and periodically; never from an ISR/RDM callback.
 * off must change actual product output and IDENTIFY_DEVICE GET state, not
 * just the timer. Queue retry retains the exact SD/Off value on backpressure. */
bool rdm_v51_identify_service_task(dmx_port_t,v51_identify_bank_t *,uint64_t now,
                                   v51_identify_member_action_t off,void *ctx);

/* Atomically verify the transmitted ACK_TIMER's still-owned token and start
 * a reserved unicast operation. The caller must pass the token reserved for
 * this specific operation, not merely another request for the same target.
 * On failure the caller retains ownership and must cancel and release the
 * operation as appropriate. This never executes the application action. */
bool rdm_v51_identify_start(dmx_port_t, v51_identify_ops_t *,
                            v51_identify_op_id_t, uint64_t token);

/* Finish a confirmed operation. The application owns the bank and
 * operation storage and must serialize every access using the driver's mux.
 * A unicast token must originate from the registered IDENTIFY_DEVICE SET for the
 * same subdevice. No action, clock callback or blocking application work is
 * invoked. A RETRY retains the operation; never repeat the physical action.
 * An UNCERTAIN result requires explicit application reconciliation. */
v51_identify_complete_t rdm_v51_identify_complete(
    dmx_port_t, v51_identify_ops_t *, v51_identify_bank_t *,
    v51_identify_op_id_t, v51_identify_result_t, uint64_t now);

/* Internal; caller owns driver mux. */
bool rdm_v51_identify_owned_locked(const dmx_parameter_t *);
void rdm_v51_identify_reset_locked(dmx_driver_t *);
void rdm_v51_identify_removed_locked(dmx_driver_t *, uint16_t);
void rdm_v51_identify_timer_finished_locked(dmx_driver_t *, uint64_t, bool);
bool rdm_v51_identify_all_owned_locked(dmx_driver_t *);
size_t rdm_v51_identify_all_locked(dmx_port_t, dmx_driver_t *, const rdm_header_t *,
                                   const dmx_rx_lease_t *, bool answerless);

/* Internal responder path for FACTORY_DEFAULTS/IDENTIFY_TIMEOUT ALL. */
bool rdm_v51_control_all_enabled_locked(dmx_driver_t *,rdm_pid_t);
size_t rdm_v51_control_all_locked(dmx_port_t,dmx_driver_t *,const rdm_header_t *,
                                  const dmx_rx_lease_t *,bool answerless);
#ifdef __cplusplus
}
#endif
#endif
