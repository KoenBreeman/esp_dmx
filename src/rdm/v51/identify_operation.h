#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The owner and slots are application-owned and must outlive every operation,
 * including uncertain ones. All access requires the same external
 * serialization; none of these functions calls an application action. */
typedef enum {
  V51_IDENTIFY_OP_FREE,
  V51_IDENTIFY_OP_RESERVED,
  V51_IDENTIFY_OP_READY,
  V51_IDENTIFY_OP_RUNNING,
  V51_IDENTIFY_OP_SUCCEEDED,
  V51_IDENTIFY_OP_REJECTED,
  V51_IDENTIFY_OP_UNCERTAIN,
  V51_IDENTIFY_OP_REVOKED_SUCCEEDED,
  V51_IDENTIFY_OP_CANCELLED,
  V51_IDENTIFY_OP_RECONCILED_UNCHANGED,
  V51_IDENTIFY_OP_RECONCILED_APPLIED
} v51_identify_op_state_t;

typedef enum {
  V51_IDENTIFY_OP_UNICAST,
  V51_IDENTIFY_OP_BROADCAST,
  V51_IDENTIFY_OP_EXPIRY
} v51_identify_op_kind_t;

/* SUCCESS is application execution confirmation, not hardware feedback.
 * REJECTED guarantees no action side effects; otherwise report UNCERTAIN. */
typedef enum {
  V51_IDENTIFY_RESULT_SUCCESS,
  V51_IDENTIFY_RESULT_REJECTED,
  V51_IDENTIFY_RESULT_UNCERTAIN
} v51_identify_result_t;

typedef struct {
  uint64_t id;
  uint64_t generation;
  uint16_t sub_device;
} v51_identify_op_id_t;

typedef struct {
  v51_identify_op_id_t identity;
  uint64_t response_token;
  v51_identify_op_state_t state;
  v51_identify_op_kind_t kind;
  bool active;
} v51_identify_op_t;

typedef struct {
  v51_identify_op_t *slots;
  size_t capacity;
  uint64_t generation;
  uint64_t last_id;
  bool accepting;
} v51_identify_ops_t;

/* Initialize a zero-initialized owner once. The caller supplies stable storage
 * and a nonzero generation not reused by earlier owner lifetimes for this
 * port. A subdevice may own at most one operation, including unresolved
 * results. */
bool v51_identify_ops_init(v51_identify_ops_t *, v51_identify_op_t *, size_t, uint64_t generation);
bool v51_identify_op_reserve(v51_identify_ops_t *, uint16_t, bool,
                             v51_identify_op_kind_t, v51_identify_op_id_t *);

/* Arm only after all external resources are reserved. The caller must verify
 * that a unicast token identifies an ACK_TIMER whose transmission was
 * confirmed; this function checks only that the token is nonzero. Broadcast
 * and expiry use zero and require their own reserved delivery resources. */
bool v51_identify_op_arm(v51_identify_ops_t *, v51_identify_op_id_t, uint64_t token);
bool v51_identify_op_start(v51_identify_ops_t *, v51_identify_op_id_t);
bool v51_identify_op_confirm(v51_identify_ops_t *, v51_identify_op_id_t,
                             v51_identify_result_t);

/* Cancellation never assumes an in-flight action was reversed. A running
 * operation becomes uncertain; an uncommitted confirmed success remains
 * distinguishable. Normal confirmation is then rejected. Reconcile only
 * after the old action cannot make further changes and the application has
 * confirmed the resulting state or rollback. */
bool v51_identify_op_cancel(v51_identify_ops_t *, v51_identify_op_id_t);
bool v51_identify_op_reconcile(v51_identify_ops_t *, v51_identify_op_id_t,
                               bool confirmed_applied);
void v51_identify_ops_close(v51_identify_ops_t *);
bool v51_identify_ops_reopen(v51_identify_ops_t *);

/* A terminal slot still owns its external resources. Release only after the
 * caller has completed response publication or cancellation and, for an
 * applied result, coherent state commit or explicit reconciliation. */
bool v51_identify_op_release(v51_identify_ops_t *, v51_identify_op_id_t);
const v51_identify_op_t *v51_identify_op_find(const v51_identify_ops_t *,
                                              v51_identify_op_id_t);

#ifdef __cplusplus
}
#endif
