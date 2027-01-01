#pragma once
#ifdef ESP_DMX_V51_CONTROLS
#include "esp_dmx.h"
#include "identify_operation.h"
#include "rdm_v51_controls.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  V51_IDENTIFY_COMPLETE_OK,
  V51_IDENTIFY_COMPLETE_RETRY,
  V51_IDENTIFY_COMPLETE_UNCERTAIN,
  V51_IDENTIFY_COMPLETE_REVOKED,
  V51_IDENTIFY_COMPLETE_INVALID
} v51_identify_complete_t;

/* Borrowed until successful port deletion. Configure the bank and owner
 * before binding; thereafter only these task-side APIs and the driver may
 * access their mutable state. The application executes work after take
 * returns, outside all driver locks, and retries only publication. */
typedef struct v51_identify_binding {
  v51_identify_ops_t *operations;
  v51_identify_bank_t *bank;
  uint32_t response_delay_ms;
} v51_identify_binding_t;

typedef struct {
  v51_identify_bank_t *bank;
  bool (*clock)(void *,uint64_t *);
  void *clock_ctx;
} v51_identify_bank_owner_t;
bool rdm_v51_register_identify_bank(dmx_port_t, uint16_t, v51_identify_bank_owner_t *);

bool rdm_v51_identify_bind(dmx_port_t, v51_identify_binding_t *);
bool rdm_v51_identify_take(dmx_port_t, v51_identify_binding_t *, uint64_t now,
                           v51_identify_op_t *work);
/* Retry a confirmed OFF event and claim a due expiry, or provide the time
 * until the next eligible deadline (UINT64_MAX means no scheduler wake).
 * A rejected expiry remains parked until acknowledged by rolled_back. */
bool rdm_v51_identify_expiry_take(dmx_port_t, v51_identify_binding_t *, uint64_t now,
                                  v51_identify_op_t *work, uint64_t *delay_us);
v51_identify_complete_t rdm_v51_identify_finish(
    dmx_port_t, v51_identify_binding_t *, v51_identify_op_id_t,
    v51_identify_result_t, uint64_t now);
/* Call only after the old action cannot run again and the application has
 * confirmed rollback to the last committed output. After successful port
 * deletion the owner can instead be reconciled directly by its sole owner. */
bool rdm_v51_identify_rolled_back(dmx_port_t, v51_identify_binding_t *,
                                  v51_identify_op_id_t);
bool rdm_v51_identify_quiesce(dmx_port_t, v51_identify_binding_t *);

#ifdef __cplusplus
}
#endif
#endif
