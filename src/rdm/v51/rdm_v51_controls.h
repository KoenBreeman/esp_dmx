#ifndef RDM_V51_CONTROLS_H
#define RDM_V51_CONTROLS_H
#include "rdm_v51_optional.h"
#ifdef __cplusplus
extern "C" {
#endif

#define V51_CONTROL_MAX_SD 512u
#define V51_CONTROL_ALL UINT16_MAX

/* A coherent snapshot of the real, addressable SDs, in SD order.
 * No root in this table. The owner retains the snapshot for the transaction. */
typedef struct {
  uint16_t sd, footprint, address;
} v51_block_member_t;
bool v51_block_summary(const v51_block_member_t *, size_t count,
                       uint16_t *total, uint16_t *base);
bool v51_block_plan(const v51_block_member_t *, size_t count, uint16_t base,
                    uint16_t *addresses, size_t capacity);

/* Optional task-side identify owner. Storage supplied by application; no new
 * thread, timer ISR or heap. All calls serialized by the actual owner, using
 * one monotonic clock. The application first preflights a transition, applies
 * its real IDENTIFY_DEVICE action and then records the accepted transition.
 * Off callback must make real IDENTIFY_DEVICE GET state off before success. */
typedef struct {
  uint16_t sd;
  v51_identify_t timer;
} v51_identify_member_t;
typedef struct {
  v51_identify_member_t *members;
  size_t count;
  uint64_t revision;
} v51_identify_bank_t;
bool v51_identify_bank_init(v51_identify_bank_t *,v51_identify_member_t *,size_t);
bool v51_identify_bank_can_transition(const v51_identify_bank_t *,uint16_t sd,bool active,uint64_t now);
bool v51_identify_bank_transition(v51_identify_bank_t *,uint16_t sd,bool active,uint64_t now);
bool v51_identify_bank_read(const v51_identify_bank_t *,uint16_t sd,uint16_t *,uint64_t *);
bool v51_identify_bank_timeout(v51_identify_bank_t *,uint16_t sd,uint16_t seconds,
                               uint64_t expected,uint64_t now);
/* Called immediately after an accepted timeout SET and from the existing
 * scheduler, independent of bus traffic. A pending off notification blocks
 * a new ON until queued, rather than losing the prior off event. */
typedef bool (*v51_identify_member_action_t)(void *,uint16_t sd);
/* Existing serialized owner only. apply must reject without side effects or
 * complete the requested action atomically. No reentry or bank changes. */
bool v51_identify_bank_admit(v51_identify_bank_t *,uint16_t sd,bool active,uint64_t now,
                             v51_identify_member_action_t apply,void *ctx);
bool v51_identify_bank_service(v51_identify_bank_t *,uint64_t now,
                               v51_identify_member_action_t off,
                               v51_identify_member_action_t event,void *ctx);
#ifdef __cplusplus
}
#endif
#endif
